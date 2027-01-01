//! What the website needs from the place where it runs.

use crate::db::{DbError, Row, Statement};

/// Which requests a limit counts together.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Limit {
    /// Sign-ins, by network address.
    SignIn,
    /// Everything a signed-in person does, by account.
    Account,
    /// Showing and changing codes, memberships and invitations, by account.
    Sensitive,
}

/// How much a line in the service log matters.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Level {
    Info,
    /// Somebody should look at it if it happens often.
    Error,
}

#[derive(Debug, Clone)]
pub struct FetchError(pub String);

impl std::fmt::Display for FetchError {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        f.write_str(&self.0)
    }
}
impl std::error::Error for FetchError {}

// The Worker has a single thread, so the futures need not be `Send`.
#[allow(async_fn_in_trait)]
pub trait Platform {
    /// UTC in milliseconds since 1970.
    fn now(&self) -> i64;

    /// Fills the buffer from the operating system's secure random generator.
    fn random(&self, buffer: &mut [u8]);

    /// Runs the statements in order as one transaction on the primary database.
    /// After an error nothing of it has been written.
    async fn batch(&self, statements: Vec<Statement>) -> Result<Vec<Vec<Row>>, DbError>;

    /// Calls the sign-in service. Redirects are not followed.
    async fn fetch(
        &self,
        request: http::Request<Vec<u8>>,
    ) -> Result<http::Response<Vec<u8>>, FetchError>;

    /// Counts a request and says whether it is still within the limit.
    async fn allow(&self, limit: Limit, key: &str) -> bool;

    /// Writes a line to the service log. Callers never pass codes, tokens,
    /// addresses or other contents of a request.
    fn log(&self, level: Level, line: &str);
}
