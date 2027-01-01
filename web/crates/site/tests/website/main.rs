//! The whole website without Cloudflare: real requests against the real
//! migrations in SQLite, with a clock the tests set and a sign-in service of
//! their own. Everybody and every code in here is invented.

mod codes;
mod operator;
mod people;
mod sign_in;
mod support;
