use axum::{
    Json,
    http::StatusCode,
    response::{IntoResponse, Response},
};
use serde_json::json;

pub type Result<T> = std::result::Result<T, Error>;

#[derive(Debug, Copy, Clone)]
pub struct Error(pub StatusCode, pub &'static str);

pub const BAD: Error = Error(StatusCode::BAD_REQUEST, "bad_request");
pub const DENIED: Error = Error(StatusCode::FORBIDDEN, "forbidden");
pub const AUTH: Error = Error(StatusCode::UNAUTHORIZED, "unauthorized");
pub const BUSY: Error = Error(StatusCode::CONFLICT, "busy");
pub const MISSING: Error = Error(StatusCode::NOT_FOUND, "unavailable");
pub const LIMITED: Error = Error(StatusCode::TOO_MANY_REQUESTS, "limit");
pub const STORE: Error = Error(StatusCode::INTERNAL_SERVER_ERROR, "storage");
pub const OFFLINE: Error = Error(StatusCode::SERVICE_UNAVAILABLE, "offline");
pub const CLOCK: Error = Error(StatusCode::SERVICE_UNAVAILABLE, "clock");
pub const CONFIG: Error = Error(StatusCode::SERVICE_UNAVAILABLE, "config");

impl IntoResponse for Error {
    fn into_response(self) -> Response {
        (self.0, Json(json!({"error": self.1}))).into_response()
    }
}

impl From<rusqlite::Error> for Error {
    fn from(_: rusqlite::Error) -> Self {
        STORE
    }
}
impl From<std::io::Error> for Error {
    fn from(_: std::io::Error) -> Self {
        STORE
    }
}
impl From<serde_json::Error> for Error {
    fn from(_: serde_json::Error) -> Self {
        BAD
    }
}
