//! The database as the website sees it: statements with parameters, run
//! together as one transaction. Cloudflare D1 is behind it in production and
//! plain SQLite in the tests.

use serde_json::{Map, Value as Json};

/// A parameter of a statement.
#[derive(Debug, Clone, PartialEq)]
pub enum Value {
    Null,
    Int(i64),
    Text(String),
}

impl From<i64> for Value {
    fn from(value: i64) -> Self {
        Self::Int(value)
    }
}
impl From<&str> for Value {
    fn from(value: &str) -> Self {
        Self::Text(value.to_owned())
    }
}
impl From<&String> for Value {
    fn from(value: &String) -> Self {
        Self::Text(value.clone())
    }
}
impl From<String> for Value {
    fn from(value: String) -> Self {
        Self::Text(value)
    }
}
impl<T: Into<Value>> From<Option<T>> for Value {
    fn from(value: Option<T>) -> Self {
        value.map_or(Self::Null, Into::into)
    }
}

/// One SQL statement. Parameters are written `?1`, `?2` and so on.
#[derive(Debug, Clone, PartialEq)]
pub struct Statement {
    pub sql: String,
    pub params: Vec<Value>,
}

/// `sql!("SELECT ?1", id)`: a statement with its parameters.
#[macro_export]
macro_rules! sql {
    ($sql:expr $(, $param:expr)* $(,)?) => {
        $crate::db::Statement {
            sql: ($sql).to_string(),
            params: vec![$($crate::db::Value::from($param)),*],
        }
    };
}

#[derive(Debug, Clone, PartialEq)]
pub enum DbError {
    /// A rule of the schema was broken, and nothing of the batch was written.
    /// The text names the table and columns, never a value.
    Constraint(String),
    Other(String),
}

impl DbError {
    /// Sorts an error by the message, which is the same in SQLite and D1.
    pub fn from_message(message: &str) -> Self {
        if message.contains("constraint failed") {
            Self::Constraint(message.to_owned())
        } else {
            Self::Other(message.to_owned())
        }
    }

    /// Whether this is the failed constraint with the given name or column.
    pub fn is(&self, constraint: &str) -> bool {
        matches!(self, Self::Constraint(message) if message.contains(constraint))
    }
}

/// A row of a result.
#[derive(Debug, Clone)]
pub struct Row(pub Map<String, Json>);

impl Row {
    pub fn text(&self, column: &str) -> String {
        self.opt_text(column).unwrap_or_default()
    }

    pub fn opt_text(&self, column: &str) -> Option<String> {
        self.0.get(column).and_then(Json::as_str).map(str::to_owned)
    }

    pub fn int(&self, column: &str) -> i64 {
        self.opt_int(column).unwrap_or_default()
    }

    /// D1 hands over every number as a JavaScript number.
    pub fn opt_int(&self, column: &str) -> Option<i64> {
        let value = self.0.get(column)?;
        value.as_i64().or_else(|| value.as_f64().map(|number| number as i64))
    }

    /// A list that the statement built with `json_group_array`.
    pub fn list(&self, column: &str) -> Vec<Json> {
        self.opt_text(column).and_then(|text| serde_json::from_str(&text).ok()).unwrap_or_default()
    }
}
