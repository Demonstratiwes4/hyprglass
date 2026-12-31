//! Minimal hyprlang parser: `$var = value`, `section { }` blocks, `key = value`
//! and `#` comments. Keys inside blocks are flattened to `section.key`.

use std::collections::HashMap;
use std::fmt;

#[derive(Debug)]
pub struct ParseError {
    pub line: usize,
    pub msg: String,
}

impl fmt::Display for ParseError {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        write!(f, "config line {}: {}", self.line, self.msg)
    }
}

impl std::error::Error for ParseError {}

fn err(line: usize, msg: impl Into<String>) -> ParseError {
    ParseError { line, msg: msg.into() }
}

#[derive(Debug, Default)]
pub struct Config {
    values: HashMap<String, String>,
}

impl Config {
    pub fn parse(src: &str) -> Result<Config, ParseError> {
        let mut cfg = Config::default();
        let mut vars: HashMap<String, String> = HashMap::new();
        let mut scope: Vec<String> = Vec::new();

        for (idx, raw) in src.lines().enumerate() {
            let line_no = idx + 1;
            let line = match raw.find('#') {
                Some(pos) => &raw[..pos],
                None => raw,
            }
            .trim();

            if line.is_empty() {
                continue;
            }
            if line == "}" {
                if scope.pop().is_none() {
                    return Err(err(line_no, "unexpected '}'"));
                }
                continue;
            }
            if let Some(name) = line.strip_suffix('{') {
                let name = name.trim();
                if name.is_empty() || !name.chars().all(is_ident_char) {
                    return Err(err(line_no, format!("invalid section name '{name}'")));
                }
                scope.push(name.to_string());
                continue;
            }

            let (key, value) = line
                .split_once('=')
                .ok_or_else(|| err(line_no, "expected 'key = value', 'section {' or '}'"))?;
            let key = key.trim();
            let value = expand(value.trim(), &vars);
            if key.is_empty() {
                return Err(err(line_no, "missing key before '='"));
            }

            if let Some(var) = key.strip_prefix('$') {
                vars.insert(var.to_string(), value);
                continue;
            }

            let full = if scope.is_empty() {
                key.to_string()
            } else {
                format!("{}.{}", scope.join("."), key)
            };
            cfg.values.insert(full, value);
        }

        if !scope.is_empty() {
            return Err(err(src.lines().count(), format!("unclosed block '{}'", scope.join("."))));
        }
        Ok(cfg)
    }

    pub fn get(&self, key: &str) -> Option<&str> {
        self.values.get(key).map(|s| s.as_str())
    }

    pub fn f32_or(&self, key: &str, default: f32) -> f32 {
        self.get(key).and_then(|v| v.parse::<f32>().ok()).unwrap_or(default)
    }

    pub fn u32_or(&self, key: &str, default: u32) -> u32 {
        self.get(key).and_then(|v| v.parse::<u32>().ok()).unwrap_or(default)
    }

    pub fn color_or(&self, key: &str, default: [f32; 4]) -> [f32; 4] {
        self.get(key).and_then(parse_color).unwrap_or(default)
    }
}

fn is_ident_char(c: char) -> bool {
    c.is_ascii_alphanumeric() || c == '_' || c == '-'
}

/// Replaces `$name` occurrences with the variable value. Unknown names are kept as-is.
fn expand(value: &str, vars: &HashMap<String, String>) -> String {
    let mut out = String::with_capacity(value.len());
    let mut chars = value.char_indices().peekable();
    while let Some((i, c)) = chars.next() {
        if c != '$' {
            out.push(c);
            continue;
        }
        let start = i + 1;
        let mut end = start;
        while let Some(&(j, nc)) = chars.peek() {
            if is_ident_char(nc) {
                end = j + nc.len_utf8();
                chars.next();
            } else {
                break;
            }
        }
        let name = &value[start..end];
        match vars.get(name) {
            Some(v) if !name.is_empty() => out.push_str(v),
            _ => {
                out.push('$');
                out.push_str(name);
            }
        }
    }
    out
}

/// Parses `rgba(r,g,b,a)` (r,g,b in 0..255, a in 0..1) or `rgb(r,g,b)`.
pub fn parse_color(s: &str) -> Option<[f32; 4]> {
    let s = s.trim();
    let inner = s
        .strip_prefix("rgba(")
        .or_else(|| s.strip_prefix("rgb("))?
        .strip_suffix(')')?;
    let parts: Vec<f32> = inner
        .split(',')
        .map(|p| p.trim().parse::<f32>().ok())
        .collect::<Option<Vec<f32>>>()?;
    match parts.as_slice() {
        [r, g, b] => Some([r / 255.0, g / 255.0, b / 255.0, 1.0]),
        [r, g, b, a] => Some([r / 255.0, g / 255.0, b / 255.0, a.clamp(0.0, 1.0)]),
        _ => None,
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn parses_sections_and_variables() {
        let cfg = Config::parse("$c = rgba(1,2,3,0.5)\nglass {\n  tint = $c # note\n  blur = 4\n}\n")
            .unwrap();
        assert_eq!(cfg.get("glass.tint"), Some("rgba(1,2,3,0.5)"));
        assert_eq!(cfg.f32_or("glass.blur", 0.0), 4.0);
    }

    #[test]
    fn rejects_unclosed_block() {
        assert!(Config::parse("glass {\n blur = 1\n").is_err());
    }

    #[test]
    fn parses_colors() {
        assert_eq!(parse_color("rgb(255,0,0)"), Some([1.0, 0.0, 0.0, 1.0]));
        assert_eq!(parse_color("nope"), None);
    }
}
