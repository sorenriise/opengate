//! What the API answers when it does not do what was asked.

use crate::db::DbError;

/// An answer for the person. It never contains a code, a token or an address.
#[derive(Debug, Clone, PartialEq)]
pub struct Problem {
    pub status: u16,
    /// Stable name for the browser code and the tests.
    pub code: &'static str,
    pub message: &'static str,
}

#[derive(Debug, Clone, PartialEq)]
pub enum Failure {
    Problem(Problem),
    /// The database refused or failed. Answered as an internal error unless
    /// the caller knows what a broken constraint means.
    Db(DbError),
    /// A defect or a wrong setting, for the service log.
    Internal(&'static str),
}

pub type Result<T> = std::result::Result<T, Failure>;

impl From<DbError> for Failure {
    fn from(error: DbError) -> Self {
        Self::Db(error)
    }
}

fn problem(status: u16, code: &'static str, message: &'static str) -> Failure {
    Failure::Problem(Problem { status, code, message })
}

pub fn bad_request(code: &'static str, message: &'static str) -> Failure {
    problem(400, code, message)
}

pub fn signed_out() -> Failure {
    problem(401, "signed_out", "Sign in to continue.")
}

pub fn denied(code: &'static str, message: &'static str) -> Failure {
    problem(403, code, message)
}

pub fn not_found() -> Failure {
    problem(404, "not_found", "This does not exist, or you have no access to it.")
}

pub fn method_not_allowed() -> Failure {
    problem(405, "method_not_allowed", "This address does not support the request.")
}

pub fn conflict(code: &'static str, message: &'static str) -> Failure {
    problem(409, code, message)
}

pub fn changed() -> Failure {
    conflict("changed", "This was changed in the meantime. Load it again, then repeat your change.")
}

pub fn invalid(code: &'static str, message: &'static str) -> Failure {
    problem(422, code, message)
}

pub fn too_many() -> Failure {
    problem(429, "too_many_requests", "Too many requests. Wait a minute, then try again.")
}
