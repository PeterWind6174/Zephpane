use crate::{
    crypto::{Proof, decode},
    error::*,
    oidc,
    service::Service,
    storage::audit,
};
use axum::{
    Json, Router,
    body::Bytes,
    extract::{
        DefaultBodyLimit, Path, Request, State,
        ws::{Message, WebSocket, WebSocketUpgrade},
    },
    http::{HeaderMap, StatusCode, header},
    middleware::{self, Next},
    response::{Html, IntoResponse, Response},
    routing::{get, post},
};
use serde_json::{Value, json};
use std::{
    sync::{Arc, Mutex},
    time::Duration,
};
use tokio::{net::TcpListener, sync::Semaphore, time};
use tower_http::timeout::TimeoutLayer;

const LIMIT: usize = 48 * 1024;
#[derive(Clone)]
struct App {
    service: Arc<Mutex<Service>>,
    provider: Option<Arc<oidc::Provider>>,
    origin: Arc<String>,
    host: Arc<String>,
    requests: Arc<Semaphore>,
    sockets: Arc<Semaphore>,
    passwords: Arc<Semaphore>,
}

impl App {
    async fn run<T: Send + 'static>(
        &self,
        op: impl FnOnce(&mut Service) -> Result<T> + Send + 'static,
    ) -> Result<T> {
        self.worker(move |state| {
            let mut s = state.lock().map_err(|_| STORE)?;
            op(&mut s)
        })
        .await
    }
    async fn worker<T: Send + 'static>(
        &self,
        op: impl FnOnce(&Mutex<Service>) -> Result<T> + Send + 'static,
    ) -> Result<T> {
        let permit = self
            .requests
            .clone()
            .try_acquire_owned()
            .map_err(|_| LIMITED)?;
        let service = self.service.clone();
        tokio::task::spawn_blocking(move || {
            let _permit = permit;
            op(&service)
        })
        .await
        .map_err(|_| STORE)?
    }
}

async fn headers(State(app): State<App>, req: Request, next: Next) -> Response {
    let headers = req.headers();
    let mut response = if headers.get(header::HOST).and_then(|s| s.to_str().ok())
        != Some(app.host.as_str())
        || headers
            .get(header::ORIGIN)
            .is_some_and(|o| o.as_bytes() != app.origin.as_bytes())
        || req.uri().query().is_some()
    {
        DENIED.into_response()
    } else {
        next.run(req).await
    };
    let out = response.headers_mut();
    out.insert(header::CACHE_CONTROL, "no-store".parse().unwrap());
    out.insert(header::CONTENT_SECURITY_POLICY,"default-src 'none'; style-src 'self'; script-src 'self'; connect-src 'self'; img-src 'self'; frame-ancestors 'none'; base-uri 'none'; form-action 'none'".parse().unwrap());
    out.insert(header::REFERRER_POLICY, "no-referrer".parse().unwrap());
    out.insert(header::X_CONTENT_TYPE_OPTIONS, "nosniff".parse().unwrap());
    out.insert(header::X_FRAME_OPTIONS, "DENY".parse().unwrap());
    out.insert(
        "permissions-policy",
        "camera=(), microphone=(), geolocation=(), display-capture=()"
            .parse()
            .unwrap(),
    );
    response
}

async fn health(State(app): State<App>) -> Result<Json<Value>> {
    app.run(|s| {
        s.tick()?;
        s.store
            .db
            .query_row("SELECT count(*) FROM users", [], |_| Ok(()))?;
        Ok(Json(json!({"ok":true,"v":1})))
    })
    .await
}
async fn info(State(app): State<App>) -> Result<Json<Value>> {
    app.run(|s| {
        let at = s.tick()?;
        Ok(Json(s.info(at)?))
    })
    .await
}
// Only the private reverse proxy has access to the package directory. It
// consumes X-Accel-Redirect and serves the file without blocking signaling.
async fn release(
    State(app): State<App>,
    Path(path): Path<String>,
    headers: HeaderMap,
) -> Result<Response> {
    let valid = path == "stable.json"
        || path.split_once('/').is_some_and(|(build, platform)| {
            matches!(platform, "mac" | "windows")
                && build.len() == 19
                && build.starts_with("phase1-")
                && build[7..]
                    .bytes()
                    .all(|c| c.is_ascii_hexdigit() && !c.is_ascii_uppercase())
        });
    if !valid
        || headers
            .get("x-zephpane-mirror")
            .and_then(|v| v.to_str().ok())
            != Some("1")
    {
        return Err(MISSING);
    }
    let token = headers
        .get(header::AUTHORIZATION)
        .and_then(|h| h.to_str().ok())
        .and_then(|s| s.strip_prefix("Bearer "))
        .ok_or(AUTH)?;
    let token = zeroize::Zeroizing::new(token.to_owned());
    app.run(move |s| {
        let at = s.tick()?;
        s.allow_download(&token, at)
    })
    .await?;
    Ok((
        [("x-accel-redirect", format!("/_zephpane-release/{path}"))],
        "",
    )
        .into_response())
}
async fn rpc(
    State(app): State<App>,
    Path(endpoint): Path<String>,
    headers: HeaderMap,
    body: Bytes,
) -> Result<Json<Value>> {
    if headers
        .get(header::CONTENT_TYPE)
        .and_then(|h| h.to_str().ok())
        .and_then(|h| h.split(';').next())
        != Some("application/json")
    {
        return Err(BAD);
    }
    let token = headers
        .get(header::AUTHORIZATION)
        .and_then(|h| h.to_str().ok())
        .and_then(|h| h.strip_prefix("Bearer "))
        .unwrap_or_default()
        .to_owned();
    let token = zeroize::Zeroizing::new(token);
    let password_slot = if matches!(endpoint.as_str(), "setup" | "login" | "register" | "reset") {
        Some(
            app.passwords
                .clone()
                .try_acquire_owned()
                .map_err(|_| LIMITED)?,
        )
    } else {
        None
    };
    Ok(Json(
        app.worker(move |state| {
            let _slot = password_slot;
            Service::dispatch(state, &endpoint, &token, &body)
        })
        .await?,
    ))
}

async fn oidc(
    State(app): State<App>,
    Path(action): Path<String>,
    headers: HeaderMap,
    body: Bytes,
) -> Result<Json<Value>> {
    let provider = app.provider.as_ref().ok_or(MISSING)?;
    if headers
        .get(header::CONTENT_TYPE)
        .and_then(|h| h.to_str().ok())
        != Some("application/json")
    {
        return Err(BAD);
    }
    app.run(|s| {
        let at = s.tick()?;
        s.login_budget(at)
    })
    .await?;
    let reply = match action.as_str() {
        "start" => provider.start(serde_json::from_slice(&body)?).await?,
        "finish" => {
            let (key, invite) = provider.finish(serde_json::from_slice(&body)?).await?;
            app.run(move |s| {
                let at = s.tick()?;
                s.provider_session(&key, &invite, at)
            })
            .await?
        }
        _ => return Err(MISSING),
    };
    Ok(Json(reply))
}

async fn ws(State(app): State<App>, upgrade: WebSocketUpgrade) -> Result<Response> {
    let slot = app
        .sockets
        .clone()
        .try_acquire_owned()
        .map_err(|_| LIMITED)?;
    Ok(upgrade
        .max_message_size(LIMIT)
        .max_frame_size(LIMIT)
        .on_upgrade(move |socket| async move {
            let _slot = slot;
            let _ = socket_loop(app, socket).await;
        }))
}

async fn send(socket: &mut WebSocket, reply: Value) -> Result<()> {
    time::timeout(
        Duration::from_secs(3),
        socket.send(Message::Text(reply.to_string().into())),
    )
    .await
    .map_err(|_| OFFLINE)?
    .map_err(|_| OFFLINE)
}

// One independently signed operation per frame. Notifications convey no remote data.
async fn socket_loop(app: App, mut socket: WebSocket) -> Result<()> {
    let mut identity: Option<(String, String, Option<String>)> = None;
    let mut ticker = time::interval(Duration::from_secs(1));
    let mut last = time::Instant::now();
    loop {
        tokio::select! {
            _=ticker.tick()=>{
                if last.elapsed()>Duration::from_secs(15){return Ok(())}
                if let Some((id,grant,session))=identity.clone() {
                    let status=app.run(move|s|{
                        s.tick()?;
                        if s.grants.get(&id).is_none_or(|g|g.id!=grant) {return Err(AUTH)}
                        Ok(s.occupied(&id))
                    }).await;
                    match status {
                        Err(_)=>{send(&mut socket,json!({"event":"invalidated"})).await?;return Ok(())}
                        Ok(current) if session!=current=>{
                            if let Some(user)=identity.as_mut(){user.2=current;}
                            send(&mut socket,json!({"event":"changed"})).await?;
                        }
                        _=>{}
                    }
                }
            }
            frame=socket.recv()=>{
                let Some(Ok(frame))=frame else{return Ok(())};
                let payload=match frame{
                    Message::Text(text)=>text,
                    Message::Ping(_)|Message::Pong(_)=>continue,
                    _=>return Ok(())
                };
                let result=app.run(move|s|{
                    let proof:Proof=serde_json::from_str(&payload)?;
                    let cmd:Value=serde_json::from_slice(&decode(&proof.payload)?)?;
                    let id=cmd["device"].as_str().ok_or(BAD)?.to_owned();
                    let at=s.tick()?;
                    let reply=s.device(proof,at)?;
                    let who=s.grants.get(&id).map(|g|(id.clone(),g.id.clone(),s.occupied(&id)));
                    Ok((reply,who))
                }).await;
                match result {
                    Ok((reply,who))=>{
                        last=time::Instant::now();
                        identity=who;
                        send(&mut socket,reply).await?;
                    }
                    Err(e)=>{
                        send(&mut socket,json!({"error":e.1})).await?;
                        if e.0==StatusCode::UNAUTHORIZED{return Ok(())}
                    }
                }
            }
        }
    }
}

async fn shutdown() {
    #[cfg(unix)]
    {
        if let Ok(mut term) =
            tokio::signal::unix::signal(tokio::signal::unix::SignalKind::terminate())
        {
            tokio::select! { _=tokio::signal::ctrl_c()=>{}, _=term.recv()=>{} }
            return;
        }
    }
    let _ = tokio::signal::ctrl_c().await;
}
pub async fn serve(
    listener: TcpListener,
    mut service: Service,
    provider: Option<oidc::Provider>,
) -> Result<()> {
    let at = service.tick()?;
    audit(&service.store.db, at, "started", "")?;
    let origin = service.origin.clone();
    let host = origin.split_once("://").ok_or(CONFIG)?.1.to_owned();
    let app = App {
        service: Arc::new(Mutex::new(service)),
        provider: provider.map(Arc::new),
        origin: Arc::new(origin),
        host: Arc::new(host),
        requests: Arc::new(Semaphore::new(48)),
        sockets: Arc::new(Semaphore::new(64)),
        passwords: Arc::new(Semaphore::new(2)),
    };
    let router = Router::new()
        .route(
            "/",
            get(|| async { Html(include_str!("../ui/index.html")) }),
        )
        .route(
            "/app.css",
            get(|| async {
                (
                    [(header::CONTENT_TYPE, "text/css; charset=utf-8")],
                    include_str!("../ui/app.css"),
                )
            }),
        )
        .route(
            "/app.js",
            get(|| async {
                (
                    [(header::CONTENT_TYPE, "text/javascript; charset=utf-8")],
                    include_str!("../ui/app.js"),
                )
            }),
        )
        .route("/healthz", get(health))
        .route("/v1/info", get(info))
        .route("/v1/releases/{*path}", get(release))
        .route("/v1/ws", get(ws))
        .route("/v1/oidc/{action}", post(oidc))
        .route("/v1/{endpoint}", post(rpc))
        .layer(DefaultBodyLimit::max(LIMIT))
        .layer(TimeoutLayer::with_status_code(
            StatusCode::REQUEST_TIMEOUT,
            Duration::from_secs(15),
        ))
        .layer(middleware::from_fn_with_state(app.clone(), headers))
        .with_state(app.clone());
    let maintenance = tokio::spawn(async move {
        loop {
            time::sleep(Duration::from_secs(1)).await;
            let _ = app.run(|s| s.tick()).await;
        }
    });
    println!("Listening on {}", listener.local_addr()?);
    let result = axum::serve(listener, router)
        .with_graceful_shutdown(shutdown())
        .await;
    maintenance.abort();
    result?;
    Ok(())
}
