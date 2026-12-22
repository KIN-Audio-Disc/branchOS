//! Small accessors over the `lib-json` DOM shared by the host tools.
//!
//! `lib-json` preserves numbers as their exact source text and object members
//! in order; these helpers add the Python-compatible questions the retired
//! tools asked (`isinstance(x, int)`, `.get(key)`, `isinstance(x, str)`).

use json::Value;

/// `value[key]` when `value` is an object carrying `key` (last duplicate wins
/// is NOT what `lib-json` preserves — the first match is what Python's dict
/// would hold, since JSON decoders in Python keep the last; the manifest
/// contract has no duplicate keys).
pub fn get<'a>(value: &'a Value, key: &str) -> Option<&'a Value> {
    match value {
        Value::Object(members) => members
            .iter()
            .rev()
            .find(|(k, _)| k == key)
            .map(|(_, v)| v),
        _ => None,
    }
}

/// `value[key]` only when the member is a JSON string.
pub fn get_str(value: &Value, key: &str) -> Option<String> {
    match get(value, key) {
        Some(Value::String(text)) => Some(text.clone()),
        _ => None,
    }
}

/// `isinstance(value, int)` in Python's json terms: a number literal with no
/// fraction and no exponent that fits in an `i64`.
pub fn as_int_literal(value: &Value) -> Option<i64> {
    match value {
        Value::Number(json::Number::Raw(text)) => {
            if text.contains('.') || text.contains('e') || text.contains('E') {
                return None;
            }
            text.parse::<i64>().ok()
        }
        _ => None,
    }
}

pub fn int(value: i64) -> Value {
    Value::Number(json::Number::Raw(value.to_string()))
}

pub fn str_value(value: &str) -> Value {
    Value::String(value.to_string())
}

pub fn object(pairs: Vec<(&str, Value)>) -> Value {
    Value::Object(
        pairs
            .into_iter()
            .map(|(k, v)| (k.to_string(), v))
            .collect(),
    )
}

/// Python `repr()` of a string for the refusal messages the tests pin
/// (`'audio/…'`). Non-ASCII is escaped like Python's repr does in narrow
/// builds is overkill here; the manifest keys and digests are ASCII.
pub fn py_repr(text: &str) -> String {
    let mut out = String::with_capacity(text.len() + 2);
    out.push('\'');
    for ch in text.chars() {
        match ch {
            '\'' => out.push_str("\\'"),
            '\\' => out.push_str("\\\\"),
            '\n' => out.push_str("\\n"),
            '\r' => out.push_str("\\r"),
            '\t' => out.push_str("\\t"),
            c if (c as u32) < 0x20 => out.push_str(&format!("\\x{:02x}", c as u32)),
            c => out.push(c),
        }
    }
    out.push('\'');
    out
}

/// Python `repr()` of an optional string (`None` or `'…'`).
pub fn py_repr_opt(text: Option<&str>) -> String {
    match text {
        Some(value) => py_repr(value),
        None => "None".to_string(),
    }
}

/// Python `repr()` of a sorted list of strings: `['a', 'b']`, `[]`.
pub fn py_list(items: &[String]) -> String {
    let inner: Vec<String> = items.iter().map(|s| py_repr(s)).collect();
    format!("[{}]", inner.join(", "))
}
