//! Native system-browser OIDC. Only the native app listens on the random loopback callback.
//! The provider is operator-configured; no client-supplied discovery, redirects or access tokens.
use crate::{
    crypto::{hash, matches_hash},
    error::*,
    storage::{now, secure_path},
};
use openidconnect::{
    AccessTokenHash, AuthorizationCode, ClientId, ClientSecret, CsrfToken, HttpRequest,
    HttpResponse, IssuerUrl, Nonce, OAuth2TokenResponse, PkceCodeChallenge, PkceCodeVerifier,
    RedirectUrl, TokenResponse,
    core::{CoreAuthenticationFlow, CoreClient, CoreJwsSigningAlgorithm, CoreProviderMetadata},
};
use serde::Deserialize;
use serde_json::{Value, json};
use std::{collections::HashMap, io, path::Path, time::Duration};
use tokio::sync::Mutex;
use url::Url;

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
pub struct Settings {
    issuer: String,
    client_id: String,
    client_secret: Option<String>,
    #[serde(default)]
    private_ca: bool,
}

impl Drop for Settings {
    fn drop(&mut self) {
        zeroize::Zeroize::zeroize(&mut self.client_secret);
    }
}

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
pub struct Start {
    redirect_uri: String,
}
#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
pub struct Finish {
    code: String,
    state: String,
    verifier: String,
    #[serde(default)]
    pub invite: String,
}
struct Attempt {
    expires: i64,
    redirect: RedirectUrl,
    nonce: Nonce,
    verifier_hash: String,
    metadata: CoreProviderMetadata,
}
pub struct Provider {
    settings: Settings,
    issuer: IssuerUrl,
    http: reqwest::Client,
    attempts: Mutex<HashMap<String, Attempt>>,
}
impl Provider {
    pub fn new(settings: Settings, dir: &Path) -> Result<Self> {
        let issuer = IssuerUrl::new(settings.issuer.clone()).map_err(|_| CONFIG)?;
        let url = issuer.url();
        if settings.client_id.trim().is_empty()
            || url.scheme() != "https"
            || !url.username().is_empty()
            || url.password().is_some()
            || url.query().is_some()
            || url.fragment().is_some()
        {
            return Err(CONFIG);
        }
        let mut builder = reqwest::Client::builder()
            .redirect(reqwest::redirect::Policy::none())
            .https_only(true)
            .timeout(Duration::from_secs(5))
            .no_proxy();
        if settings.private_ca {
            let path = dir.join("oidc-root.pem");
            secure_path(&path, false)?;
            let pem = std::fs::read(path)?;
            builder = builder
                .add_root_certificate(reqwest::Certificate::from_pem(&pem).map_err(|_| CONFIG)?);
        }
        Ok(Self {
            settings,
            issuer,
            http: builder.build().map_err(|_| CONFIG)?,
            attempts: Mutex::new(HashMap::new()),
        })
    }

    async fn fetch(
        issuer: IssuerUrl,
        http: reqwest::Client,
        request: HttpRequest,
    ) -> io::Result<HttpResponse> {
        let request = reqwest::Request::try_from(request).map_err(io::Error::other)?;
        if request.url().origin() != issuer.url().origin() {
            return Err(io::ErrorKind::PermissionDenied.into());
        }
        let mut response = http.execute(request).await.map_err(io::Error::other)?;
        let mut out = axum::http::Response::builder().status(response.status());
        *out.headers_mut().ok_or(io::ErrorKind::InvalidData)? = response.headers().clone();
        let mut body = Vec::new();
        while let Some(chunk) = response.chunk().await.map_err(io::Error::other)? {
            if chunk.len() + body.len() > 262_144 {
                return Err(io::ErrorKind::InvalidData.into());
            }
            body.extend_from_slice(&chunk);
        }
        out.body(body).map_err(io::Error::other)
    }

    pub async fn start(&self, req: Start) -> Result<Value> {
        let url = Url::parse(&req.redirect_uri).map_err(|_| BAD)?;
        if url.scheme() != "http"
            || !matches!(url.host_str(), Some("127.0.0.1" | "[::1]"))
            || !matches!(url.port(), Some(1024..=65535))
            || url.path() != "/oidc/callback"
            || !url.username().is_empty()
            || url.password().is_some()
            || url.query().is_some()
            || url.fragment().is_some()
            || url.as_str() != req.redirect_uri
        {
            return Err(BAD);
        }
        let redirect = RedirectUrl::new(req.redirect_uri).map_err(|_| BAD)?;
        let metadata = CoreProviderMetadata::discover_async(self.issuer.clone(), &|r| {
            Self::fetch(self.issuer.clone(), self.http.clone(), r)
        })
        .await
        .map_err(|_| OFFLINE)?;
        if metadata.authorization_endpoint().url().origin() != self.issuer.url().origin()
            || metadata
                .token_endpoint()
                .is_none_or(|u| u.url().origin() != self.issuer.url().origin())
        {
            return Err(CONFIG);
        }
        let client = CoreClient::from_provider_metadata(
            metadata.clone(),
            ClientId::new(self.settings.client_id.clone()),
            None,
        )
        .set_redirect_uri(redirect.clone());
        let (challenge, verifier) = PkceCodeChallenge::new_random_sha256();
        let (url, state, nonce) = client
            .authorize_url(
                CoreAuthenticationFlow::AuthorizationCode,
                CsrfToken::new_random,
                Nonce::new_random,
            )
            .set_pkce_challenge(challenge)
            .url();
        let mut attempts = self.attempts.lock().await;
        let at = now()?;
        attempts.retain(|_, a| a.expires > at);
        if attempts.len() >= 64 {
            return Err(LIMITED);
        }
        attempts.insert(
            hash(state.secret()),
            Attempt {
                expires: at + 180,
                redirect,
                nonce,
                verifier_hash: hash(verifier.secret()),
                metadata,
            },
        );
        Ok(
            json!({"url":url.as_str(),"state":state.secret(),"verifier":verifier.secret(),"expires":at+180}),
        )
    }

    pub async fn finish(&self, req: Finish) -> Result<(String, String)> {
        let attempt = self
            .attempts
            .lock()
            .await
            .remove(&hash(&req.state))
            .ok_or(AUTH)?;
        if attempt.expires <= now()?
            || !matches_hash(&req.verifier, &attempt.verifier_hash)
            || req.code.is_empty()
        {
            return Err(AUTH);
        }
        let client = CoreClient::from_provider_metadata(
            attempt.metadata,
            ClientId::new(self.settings.client_id.clone()),
            self.settings.client_secret.clone().map(ClientSecret::new),
        )
        .set_redirect_uri(attempt.redirect);
        let tokens = client
            .exchange_code(AuthorizationCode::new(req.code))
            .map_err(|_| CONFIG)?
            .set_pkce_verifier(PkceCodeVerifier::new(req.verifier))
            .request_async(&|r| Self::fetch(self.issuer.clone(), self.http.clone(), r))
            .await
            .map_err(|_| AUTH)?;
        let time = now()?;
        let verifier = client
            .id_token_verifier()
            .set_allowed_algs([
                CoreJwsSigningAlgorithm::RsaSsaPkcs1V15Sha256,
                CoreJwsSigningAlgorithm::EcdsaP256Sha256,
            ])
            .set_issue_time_verifier_fn(move |t| {
                if (time - 210..=time + 30).contains(&t.timestamp()) {
                    Ok(())
                } else {
                    Err("iat".into())
                }
            });
        let token = tokens.id_token().ok_or(AUTH)?;
        let claims = token.claims(&verifier, &attempt.nonce).map_err(|_| AUTH)?;
        if claims.audiences().len() != 1
            || claims
                .authorized_party()
                .is_some_and(|p| p.as_str() != self.settings.client_id)
            || claims.subject().as_str().is_empty()
            || time >= attempt.expires
        {
            return Err(AUTH);
        }
        if let Some(expected) = claims.access_token_hash() {
            let actual = AccessTokenHash::from_token(
                tokens.access_token(),
                token.signing_alg().map_err(|_| AUTH)?,
                token.signing_key(&verifier).map_err(|_| AUTH)?,
            )
            .map_err(|_| AUTH)?;
            if actual != *expected {
                return Err(AUTH);
            }
        }
        let key = hash(serde_json::to_vec(&(
            self.settings.issuer.as_str(),
            claims.subject().as_str(),
        ))?);
        Ok((key, req.invite))
    }
}
