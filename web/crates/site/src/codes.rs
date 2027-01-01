//! Access codes: what is allowed, how new ones are chosen, and what the website
//! may say about a code at the gate.

use crate::platform::Platform;

/// The codes of the bench system are printed in the public repository, so they
/// must never open a real gate.
const PUBLIC_TEST_CODES: [&str; 2] = ["1882", "111222"];

/// A gate that has not reported for two of its 15-minute intervals.
const REPORT_IS_OLD_AFTER: i64 = 30 * 60 * 1000;

/// Whether the keypad can take this code: 4 to 6 decimal digits.
pub fn is_well_formed(code: &str) -> bool {
    (4..=6).contains(&code.len()) && code.bytes().all(|byte| byte.is_ascii_digit())
}

pub fn is_public_test_code(code: &str) -> bool {
    PUBLIC_TEST_CODES.contains(&code)
}

/// Six digits, each of the 1,000,000 possible codes with the same probability.
pub fn generate(platform: &impl Platform) -> String {
    const CODES: u32 = 1_000_000;
    const LIMIT: u32 = u32::MAX - u32::MAX % CODES;
    loop {
        let mut bytes = [0; 4];
        platform.random(&mut bytes);
        let number = u32::from_le_bytes(bytes);
        // The numbers above the last full million would favor low codes.
        if number < LIMIT {
            let code = format!("{:06}", number % CODES);
            if !is_public_test_code(&code) {
                return code;
            }
        }
    }
}

/// What is known about a change at the gate itself.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum GateStatus {
    /// Saved here. No gate of this area has ever reported.
    AwaitingConnection,
    /// Saved here, and not yet confirmed by the gate.
    Pending,
    /// The gate reported other contents for this change.
    Failed,
    /// The gate reported that it has this change.
    Confirmed,
    /// It was confirmed, but the gate has not reported lately.
    Stale,
}

impl GateStatus {
    pub fn name(self) -> &'static str {
        match self {
            Self::AwaitingConnection => "awaiting_connection",
            Self::Pending => "pending",
            Self::Failed => "failed",
            Self::Confirmed => "confirmed",
            Self::Stale => "stale",
        }
    }
}

/// What the gate has reported about the block that holds a code.
#[derive(Debug, Clone, Copy, Default)]
pub struct GateReports {
    pub last_report_at: Option<i64>,
    pub confirmed_revision: Option<i64>,
    pub failed_revision: Option<i64>,
}

/// Status of a change that is part of the area since `change_revision`.
pub fn gate_status(change_revision: i64, reports: GateReports, now: i64) -> GateStatus {
    let Some(last_report_at) = reports.last_report_at else {
        return GateStatus::AwaitingConnection;
    };
    let covers = |revision: Option<i64>| revision.is_some_and(|known| known >= change_revision);
    if covers(reports.confirmed_revision) {
        if now - last_report_at > REPORT_IS_OLD_AFTER {
            GateStatus::Stale
        } else {
            GateStatus::Confirmed
        }
    } else if covers(reports.failed_revision) {
        GateStatus::Failed
    } else {
        GateStatus::Pending
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn only_four_to_six_digits() {
        for code in ["0000", "01234", "999999"] {
            assert!(is_well_formed(code), "{code}");
        }
        for code in ["", "123", "1234567", "12a4", "12 45", "+1234", "१२३४", "1234\n"] {
            assert!(!is_well_formed(code), "{code}");
        }
    }

    #[test]
    fn status_follows_the_reports() {
        let report = |confirmed, failed| GateReports {
            last_report_at: Some(1_000),
            confirmed_revision: confirmed,
            failed_revision: failed,
        };
        let status = |reports| gate_status(10, reports, 1_000);
        assert_eq!(status(GateReports::default()), GateStatus::AwaitingConnection);
        assert_eq!(status(report(None, None)), GateStatus::Pending);
        assert_eq!(status(report(Some(9), None)), GateStatus::Pending);
        assert_eq!(status(report(Some(9), Some(9))), GateStatus::Pending);
        assert_eq!(status(report(Some(9), Some(10))), GateStatus::Failed);
        assert_eq!(status(report(Some(10), Some(10))), GateStatus::Confirmed);
        assert_eq!(status(report(Some(11), None)), GateStatus::Confirmed);

        let confirmed = report(Some(10), None);
        assert_eq!(gate_status(10, confirmed, 1_000 + 1_800_000), GateStatus::Confirmed);
        assert_eq!(gate_status(10, confirmed, 1_001 + 1_800_000), GateStatus::Stale);
    }
}
