#[derive(Copy, Clone, PartialEq, Eq)]
enum FmtLexState {
    Normal,
    BlockComment,
    StringLit,
    TripleStringLit,
    RawStringLit,
    RawTripleStringLit,
}

#[derive(Copy, Clone)]
struct ActiveFmtString {
    is_triple: bool,
    is_interp: bool,
    is_raw: bool,
}

fn is_assign_like_pair(a: u8, b: u8) -> bool {
    matches!(
        (a, b),
        (b':', b'=')
            | (b'=', b'>')
            | (b'=', b'=')
            | (b'!', b'=')
            | (b'<', b'=')
            | (b'>', b'=')
            | (b'&', b'&')
            | (b'|', b'|')
            | (b'|', b'>')
            | (b'+', b'=')
            | (b'-', b'=')
            | (b'*', b'=')
            | (b'/', b'=')
            | (b'%', b'=')
    )
}

fn format_code_segment(raw: &str) -> String {
    let b = raw.as_bytes();
    let mut out = Vec::<u8>::with_capacity(b.len() + 16);
    let pop_trailing_space = |buf: &mut Vec<u8>| {
        while buf.last() == Some(&b' ') {
            buf.pop();
        }
    };
    let ensure_space_if_code = |buf: &mut Vec<u8>| {
        if let Some(&last) = buf.last() {
            if !matches!(last, b' ' | b'(' | b'[' | b',' | b'{') {
                buf.push(b' ');
            }
        }
    };

    let mut pending_space = false;
    let mut i = 0usize;
    while i < b.len() {
        let c = b[i];
        if c == b' ' || c == b'\t' {
            if !out.is_empty() {
                pending_space = true;
            }
            i += 1;
            continue;
        }

        if c == b'.' && i + 2 < b.len() && b[i + 1] == b'.' && b[i + 2] == b'=' {
            pop_trailing_space(&mut out);
            out.extend_from_slice(b"..=");
            pending_space = false;
            i += 3;
            continue;
        }

        if c == b'?' && i + 1 < b.len() && b[i + 1] == b'?' {
            ensure_space_if_code(&mut out);
            out.extend_from_slice(b"?? ");
            pending_space = false;
            i += 2;
            continue;
        }

        if i + 1 < b.len() && is_assign_like_pair(c, b[i + 1]) {
            ensure_space_if_code(&mut out);
            out.push(c);
            out.push(b[i + 1]);
            out.push(b' ');
            pending_space = false;
            i += 2;
            continue;
        }

        if c == b'=' && (i == 0 || !matches!(b[i - 1], b'!' | b'<' | b'>' | b':')) {
            ensure_space_if_code(&mut out);
            out.extend_from_slice(b"= ");
            pending_space = false;
            i += 1;
            continue;
        }

        if c == b',' || c == b';' {
            pop_trailing_space(&mut out);
            out.push(c);
            out.push(b' ');
            pending_space = false;
            i += 1;
            continue;
        }

        if c == b':' && (i + 1 >= b.len() || b[i + 1] != b'=') {
            if pending_space && !out.is_empty() && out.last() != Some(&b' ') {
                out.push(b' ');
            }
            out.extend_from_slice(b": ");
            pending_space = false;
            i += 1;
            continue;
        }

        if c == b')' || c == b']' {
            pop_trailing_space(&mut out);
            out.push(c);
            pending_space = false;
            i += 1;
            continue;
        }

        if c == b'(' || c == b'[' || c == b'.' {
            if pending_space && (c == b'(' || c == b'[') {
                if let Some(&prev) = out.last() {
                    let mut keep_space = matches!(prev, b',' | b'=' | b':' | b'>' | b'&' | b'|');
                    if !keep_space {
                        let ends_with_word = |buf: &[u8], w: &[u8]| -> bool {
                            if buf.len() < w.len() {
                                return false;
                            }
                            let pos = buf.len() - w.len();
                            if pos > 0 && (buf[pos - 1].is_ascii_alphanumeric() || buf[pos - 1] == b'_') {
                                return false;
                            }
                            &buf[pos..] == w
                        };
                        for kw in [
                            b"enil".as_slice(),
                            b"varai",
                            b"ovvoru",
                            b"poruthu",
                            b"thiruppu",
                            b"seyal",
                            b"allathu",
                            b"ul",
                        ] {
                            if ends_with_word(&out, kw) {
                                keep_space = true;
                                break;
                            }
                        }
                    }
                    if keep_space && out.last() != Some(&b' ') {
                        out.push(b' ');
                    }
                }
            }
            out.push(c);
            pending_space = false;
            i += 1;
            continue;
        }

        if c == b'{' {
            ensure_space_if_code(&mut out);
            out.push(b'{');
            pending_space = true;
            i += 1;
            continue;
        }

        if c == b'}' {
            if out.last() == Some(&b'{') {
                // Keep `{}` compact
            } else if pending_space && !matches!(out.last(), None | Some(&b' ') | Some(&b'{')) {
                out.push(b' ');
            }
            out.push(b'}');
            pending_space = true;
            i += 1;
            continue;
        }

        if pending_space && !matches!(out.last(), None | Some(&b' ') | Some(&b'(') | Some(&b'[') | Some(&b'.')) {
            out.push(b' ');
        }
        out.push(c);
        pending_space = false;
        i += 1;
    }

    pop_trailing_space(&mut out);
    String::from_utf8_lossy(&out).into_owned()
}

pub fn format_iyal_source(input: &str) -> String {
    let mut raw_lines: Vec<&str> = Vec::new();
    let mut start = 0usize;
    let bytes = input.as_bytes();
    let mut idx = 0usize;
    while idx < bytes.len() {
        if bytes[idx] == b'\r' {
            raw_lines.push(&input[start..idx]);
            if idx + 1 < bytes.len() && bytes[idx + 1] == b'\n' {
                idx += 1;
            }
            start = idx + 1;
        } else if bytes[idx] == b'\n' {
            raw_lines.push(&input[start..idx]);
            start = idx + 1;
        }
        idx += 1;
    }
    raw_lines.push(&input[start..]);

    let mut out_lines: Vec<String> = Vec::new();
    let mut brace_depth: i32 = 0;
    let mut state = FmtLexState::Normal;
    let mut str_stack: Vec<ActiveFmtString> = Vec::new();
    let mut interp_brace_stack: Vec<i32> = Vec::new();

    for line in raw_lines {
        let trimmed_right = line.trim_end_matches(|c| c == ' ' || c == '\t');
        if state == FmtLexState::RawStringLit || state == FmtLexState::StringLit {
            str_stack.pop();
            state = FmtLexState::Normal;
        }

        let started_normal = state == FmtLexState::Normal;
        let code_line: &str;
        let mut line_indent = 0usize;

        if started_normal {
            code_line = trimmed_right.trim_start_matches(|c| c == ' ' || c == '\t');
            if code_line.is_empty() {
                if !out_lines.last().map_or(true, |l| l.is_empty()) {
                    out_lines.push(String::new());
                }
                continue;
            }
            let mut leading_close = 0i32;
            for ch in code_line.bytes() {
                if ch == b'}' {
                    leading_close += 1;
                } else if ch == b' ' || ch == b'\t' {
                    continue;
                } else {
                    break;
                }
            }
            let top_level_close = match interp_brace_stack.last() {
                Some(&ic) => (leading_close - ic).max(0),
                None => leading_close,
            };
            line_indent = (brace_depth - top_level_close).max(0) as usize;
        } else {
            code_line = trimmed_right;
        }

        let mut formatted_body = String::new();
        let mut normal_accum = String::new();
        let cb = code_line.as_bytes();

        let flush_normal = |formatted_body: &mut String, normal_accum: &mut String| {
            if normal_accum.is_empty() {
                return;
            }
            let seg = format_code_segment(normal_accum);
            if !formatted_body.is_empty()
                && !seg.is_empty()
                && !formatted_body.ends_with(' ')
                && !seg.starts_with([',', ';', ')', ']', '.'])
            {
                let after_quote = formatted_body.ends_with('"') || formatted_body.ends_with('\'');
                let starts_op = seg.starts_with([
                    '=', '!', '<', '>', '+', '-', '*', '/', '%', '&', '|', '^',
                ]);
                if normal_accum.starts_with([' ', '\t']) || (after_quote && starts_op) {
                    formatted_body.push(' ');
                }
            }
            formatted_body.push_str(&seg);
            let ends_sep = seg.ends_with(['=', ':', ',']);
            if (normal_accum.ends_with([' ', '\t']) || ends_sep)
                && !formatted_body.is_empty()
                && !formatted_body.ends_with(' ')
            {
                formatted_body.push(' ');
            }
            normal_accum.clear();
        };

        let mut i = 0usize;
        while i < cb.len() {
            let c = cb[i];
            match state {
                FmtLexState::BlockComment => {
                    if c == b'*' && i + 1 < cb.len() && cb[i + 1] == b'/' {
                        formatted_body.push_str("*/");
                        i += 2;
                        state = FmtLexState::Normal;
                        continue;
                    }
                    let ch_len = utf8_char_len(cb[i]);
                    formatted_body.push_str(&code_line[i..i + ch_len]);
                    i += ch_len;
                }
                FmtLexState::RawStringLit => {
                    if c == b'"' {
                        formatted_body.push('"');
                        str_stack.pop();
                        state = FmtLexState::Normal;
                        i += 1;
                    } else {
                        let ch_len = utf8_char_len(cb[i]);
                        formatted_body.push_str(&code_line[i..i + ch_len]);
                        i += ch_len;
                    }
                }
                FmtLexState::RawTripleStringLit => {
                    if c == b'"' && i + 2 < cb.len() && cb[i + 1] == b'"' && cb[i + 2] == b'"' {
                        formatted_body.push_str("\"\"\"");
                        str_stack.pop();
                        state = FmtLexState::Normal;
                        i += 3;
                    } else {
                        let ch_len = utf8_char_len(cb[i]);
                        formatted_body.push_str(&code_line[i..i + ch_len]);
                        i += ch_len;
                    }
                }
                FmtLexState::TripleStringLit => {
                    let is_interp = str_stack.last().map_or(false, |s| s.is_interp);
                    if c == b'\\' && i + 1 < cb.len() {
                        formatted_body.push('\\');
                        let esc_len = utf8_char_len(cb[i + 1]);
                        formatted_body.push_str(&code_line[i + 1..i + 1 + esc_len]);
                        i += 1 + esc_len;
                    } else if c == b'{' && is_interp {
                        formatted_body.push('{');
                        interp_brace_stack.push(1);
                        state = FmtLexState::Normal;
                        i += 1;
                    } else if c == b'"' && i + 2 < cb.len() && cb[i + 1] == b'"' && cb[i + 2] == b'"' {
                        formatted_body.push_str("\"\"\"");
                        str_stack.pop();
                        state = FmtLexState::Normal;
                        i += 3;
                    } else {
                        let ch_len = utf8_char_len(cb[i]);
                        formatted_body.push_str(&code_line[i..i + ch_len]);
                        i += ch_len;
                    }
                }
                FmtLexState::StringLit => {
                    let is_interp = str_stack.last().map_or(false, |s| s.is_interp);
                    if c == b'\\' && i + 1 < cb.len() {
                        formatted_body.push('\\');
                        let esc_len = utf8_char_len(cb[i + 1]);
                        formatted_body.push_str(&code_line[i + 1..i + 1 + esc_len]);
                        i += 1 + esc_len;
                    } else if c == b'{' && is_interp {
                        formatted_body.push('{');
                        interp_brace_stack.push(1);
                        state = FmtLexState::Normal;
                        i += 1;
                    } else if c == b'"' {
                        formatted_body.push('"');
                        str_stack.pop();
                        state = FmtLexState::Normal;
                        i += 1;
                    } else {
                        let ch_len = utf8_char_len(cb[i]);
                        formatted_body.push_str(&code_line[i..i + ch_len]);
                        i += ch_len;
                    }
                }
                FmtLexState::Normal => {
                    if c == b'/' && i + 1 < cb.len() && cb[i + 1] == b'/' {
                        flush_normal(&mut formatted_body, &mut normal_accum);
                        while formatted_body.ends_with(' ') {
                            formatted_body.pop();
                        }
                        if !formatted_body.is_empty() {
                            formatted_body.push(' ');
                        }
                        formatted_body.push_str(&code_line[i..]);
                        break;
                    }
                    if c == b'/' && i + 1 < cb.len() && cb[i + 1] == b'*' {
                        flush_normal(&mut formatted_body, &mut normal_accum);
                        if !formatted_body.is_empty() && !formatted_body.ends_with(' ') {
                            formatted_body.push(' ');
                        }
                        if let Some(rel_end) = code_line[i + 2..].find("*/") {
                            let end_idx = i + 2 + rel_end + 2;
                            formatted_body.push_str(&code_line[i..end_idx]);
                            i = end_idx;
                        } else {
                            formatted_body.push_str(&code_line[i..]);
                            state = FmtLexState::BlockComment;
                            break;
                        }
                        continue;
                    }
                    let at_word_boundary = i == 0 || !(cb[i - 1].is_ascii_alphanumeric() || cb[i - 1] == b'_');
                    if at_word_boundary
                        && c == b'r'
                        && i + 3 < cb.len()
                        && cb[i + 1] == b'"'
                        && cb[i + 2] == b'"'
                        && cb[i + 3] == b'"'
                    {
                        flush_normal(&mut formatted_body, &mut normal_accum);
                        formatted_body.push_str("r\"\"\"");
                        str_stack.push(ActiveFmtString {
                            is_triple: true,
                            is_interp: false,
                            is_raw: true,
                        });
                        state = FmtLexState::RawTripleStringLit;
                        i += 4;
                        continue;
                    }
                    if at_word_boundary && c == b'r' && i + 1 < cb.len() && cb[i + 1] == b'"' {
                        flush_normal(&mut formatted_body, &mut normal_accum);
                        formatted_body.push_str("r\"");
                        str_stack.push(ActiveFmtString {
                            is_triple: false,
                            is_interp: false,
                            is_raw: true,
                        });
                        state = FmtLexState::RawStringLit;
                        i += 2;
                        continue;
                    }
                    if c == b'$'
                        && i + 3 < cb.len()
                        && cb[i + 1] == b'"'
                        && cb[i + 2] == b'"'
                        && cb[i + 3] == b'"'
                    {
                        flush_normal(&mut formatted_body, &mut normal_accum);
                        formatted_body.push_str("$\"\"\"");
                        str_stack.push(ActiveFmtString {
                            is_triple: true,
                            is_interp: true,
                            is_raw: false,
                        });
                        state = FmtLexState::TripleStringLit;
                        i += 4;
                        continue;
                    }
                    if c == b'$' && i + 1 < cb.len() && cb[i + 1] == b'"' {
                        flush_normal(&mut formatted_body, &mut normal_accum);
                        formatted_body.push_str("$\"");
                        str_stack.push(ActiveFmtString {
                            is_triple: false,
                            is_interp: true,
                            is_raw: false,
                        });
                        state = FmtLexState::StringLit;
                        i += 2;
                        continue;
                    }
                    if c == b'"' && i + 2 < cb.len() && cb[i + 1] == b'"' && cb[i + 2] == b'"' {
                        flush_normal(&mut formatted_body, &mut normal_accum);
                        formatted_body.push_str("\"\"\"");
                        str_stack.push(ActiveFmtString {
                            is_triple: true,
                            is_interp: false,
                            is_raw: false,
                        });
                        state = FmtLexState::TripleStringLit;
                        i += 3;
                        continue;
                    }
                    if c == b'"' {
                        flush_normal(&mut formatted_body, &mut normal_accum);
                        formatted_body.push('"');
                        str_stack.push(ActiveFmtString {
                            is_triple: false,
                            is_interp: false,
                            is_raw: false,
                        });
                        state = FmtLexState::StringLit;
                        i += 1;
                        continue;
                    }
                    if c == b'\'' {
                        flush_normal(&mut formatted_body, &mut normal_accum);
                        formatted_body.push('\'');
                        i += 1;
                        while i < cb.len() {
                            if cb[i] == b'\\' && i + 1 < cb.len() {
                                formatted_body.push('\\');
                                let l = utf8_char_len(cb[i + 1]);
                                formatted_body.push_str(&code_line[i + 1..i + 1 + l]);
                                i += 1 + l;
                            } else if cb[i] == b'\'' {
                                formatted_body.push('\'');
                                i += 1;
                                break;
                            } else {
                                let l = utf8_char_len(cb[i]);
                                formatted_body.push_str(&code_line[i..i + l]);
                                i += l;
                            }
                        }
                        continue;
                    }
                    if c == b'{' {
                        if let Some(last) = interp_brace_stack.last_mut() {
                            *last += 1;
                        } else {
                            brace_depth += 1;
                        }
                    } else if c == b'}' {
                        if let Some(last) = interp_brace_stack.last_mut() {
                            *last -= 1;
                            if *last == 0 {
                                interp_brace_stack.pop();
                                flush_normal(&mut formatted_body, &mut normal_accum);
                                formatted_body.push('}');
                                state = match str_stack.last() {
                                    None => FmtLexState::Normal,
                                    Some(s) if s.is_raw && s.is_triple => FmtLexState::RawTripleStringLit,
                                    Some(s) if s.is_raw => FmtLexState::RawStringLit,
                                    Some(s) if s.is_triple => FmtLexState::TripleStringLit,
                                    Some(_) => FmtLexState::StringLit,
                                };
                                i += 1;
                                continue;
                            }
                        } else {
                            brace_depth = (brace_depth - 1).max(0);
                        }
                    }
                    let ch_len = utf8_char_len(cb[i]);
                    normal_accum.push_str(&code_line[i..i + ch_len]);
                    i += ch_len;
                }
            }
        }

        flush_normal(&mut formatted_body, &mut normal_accum);
        if state == FmtLexState::Normal {
            while formatted_body.ends_with(' ') {
                formatted_body.pop();
            }
        }
        let indent = if started_normal {
            " ".repeat(line_indent * 4)
        } else {
            String::new()
        };
        out_lines.push(format!("{}{}", indent, formatted_body));
    }

    while out_lines.last().map_or(false, |l| l.is_empty()) {
        out_lines.pop();
    }
    let mut result = out_lines.join("\n");
    if !result.is_empty() {
        result.push('\n');
    }
    result
}

#[inline]
fn utf8_char_len(first_byte: u8) -> usize {
    if first_byte < 0x80 {
        1
    } else if (first_byte & 0xE0) == 0xC0 {
        2
    } else if (first_byte & 0xF0) == 0xE0 {
        3
    } else {
        4
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn formats_quotes_nested_interp_and_multiline_tails() {
        let src = "seyal f(a:en64):inmai{\nedu eq:=\"x\"==\"x\";\nedu s:=$\"hi {\"w\"} {add(a,1)}\";\nedu m:=(\"\"\"\nbody\n\"\"\",add(1,2));\n}\n";
        let out = format_iyal_source(src);
        assert!(out.contains("\"x\" == \"x\""));
        assert!(out.contains("$\"hi {\"w\"} {add(a, 1)}\""));
        assert!(out.contains("\"\"\", add(1, 2)"));
    }
}
