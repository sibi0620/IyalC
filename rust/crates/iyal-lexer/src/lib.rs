use iyal_ast::{SourceLocation, Token, TokenKind};

#[derive(Clone, Debug)]
pub struct LexError {
    pub loc: SourceLocation,
    pub message: String,
}

const SORTED_KEYWORDS: &[(&str, TokenKind)] = &[
    ("aaga", TokenKind::KwAaga),
    ("aam", TokenKind::KwAam),
    ("alavu", TokenKind::KwAlavu),
    ("alavu_of", TokenKind::KwAlavuOf),
    ("allathu", TokenKind::KwAllathu),
    ("azhi", TokenKind::KwAzhi),
    ("boolium", TokenKind::KwBoolium),
    ("edu", TokenKind::KwEdu),
    ("en16", TokenKind::KwEn16),
    ("en32", TokenKind::KwEn32),
    ("en64", TokenKind::KwEn64),
    ("en8", TokenKind::KwEn8),
    ("enil", TokenKind::KwEnil),
    ("ezhuthu", TokenKind::KwEzhuthu),
    ("illai", TokenKind::KwIllai),
    ("illayanil", TokenKind::KwIllayanil),
    ("inmai", TokenKind::KwInmai),
    ("kattamaippu", TokenKind::KwKattamaippu),
    ("maari", TokenKind::KwMaari),
    ("maradha", TokenKind::KwMaradha),
    ("matravai", TokenKind::KwMatravai),
    ("mudivil", TokenKind::KwMudivil),
    ("nilai", TokenKind::KwNilai),
    ("niruthu", TokenKind::KwNiruthu),
    ("oppu", TokenKind::KwOppu),
    ("ovvondraga", TokenKind::KwOvvondraga),
    ("ovvoru", TokenKind::KwOvvoru),
    ("pattiyal", TokenKind::KwPattiyal),
    ("poruthu", TokenKind::KwPoruthu),
    ("pothu", TokenKind::KwPothu),
    ("sei", TokenKind::KwSei),
    ("serku", TokenKind::KwSerku),
    ("seyal", TokenKind::KwSeyal),
    ("sorgal", TokenKind::KwSorgal),
    ("sothanai", TokenKind::KwSothanai),
    ("suya", TokenKind::KwSuya),
    ("thani", TokenKind::KwThani),
    ("thasam32", TokenKind::KwThasam32),
    ("thasam64", TokenKind::KwThasam64),
    ("thiruppu", TokenKind::KwThiruppu),
    ("thodakkam", TokenKind::KwThodakkam),
    ("thodaru", TokenKind::KwThodaru),
    ("thoguppu", TokenKind::KwThoguppu),
    ("u_alavu", TokenKind::KwUalavu),
    ("u_en16", TokenKind::KwUen16),
    ("u_en32", TokenKind::KwUen32),
    ("u_en64", TokenKind::KwUen64),
    ("u_en8", TokenKind::KwUen8),
    ("ul", TokenKind::KwUl),
    ("uruvakku", TokenKind::KwUruvakku),
    ("v4f32", TokenKind::KwV4f32),
    ("v4f64", TokenKind::KwV4f64),
    ("v4i32", TokenKind::KwV4i32),
    ("vagai", TokenKind::KwVagai),
    ("vaguppu", TokenKind::KwVaguppu),
    ("varai", TokenKind::KwVarai),
    ("veliyil", TokenKind::KwVeliyil),
    ("verumai", TokenKind::KwVerumai),
    ("virivu", TokenKind::KwVirivu),
];

pub fn lookup_keyword(ident: &str) -> TokenKind {
    match SORTED_KEYWORDS.binary_search_by_key(&ident, |(k, _)| *k) {
        Ok(idx) => SORTED_KEYWORDS[idx].1,
        Err(_) => TokenKind::Ident,
    }
}

pub fn lookup_numeric_suffix(suf: &str) -> Option<TokenKind> {
    match suf {
        "i8" | "en8" => Some(TokenKind::KwEn8),
        "i16" | "en16" => Some(TokenKind::KwEn16),
        "i32" | "en32" => Some(TokenKind::KwEn32),
        "i64" | "en64" => Some(TokenKind::KwEn64),
        "u8" | "u_en8" => Some(TokenKind::KwUen8),
        "u16" | "u_en16" => Some(TokenKind::KwUen16),
        "u32" | "u_en32" => Some(TokenKind::KwUen32),
        "u64" | "u_en64" => Some(TokenKind::KwUen64),
        "isize" | "alavu" => Some(TokenKind::KwAlavu),
        "usize" | "u_alavu" => Some(TokenKind::KwUalavu),
        "f32" | "thasam32" => Some(TokenKind::KwThasam32),
        "f64" | "thasam64" => Some(TokenKind::KwThasam64),
        _ => None,
    }
}

pub struct Lexer<'a> {
    src: &'a [u8],
    src_str: &'a str,
    filename: String,
    pos: usize,
    line: u32,
    col: u32,
    interp_brace_stack: Vec<usize>,
    interp_multiline_stack: Vec<bool>,
    errors: Vec<LexError>,
}

impl<'a> Lexer<'a> {
    pub fn new(source: &'a str, filename: impl Into<String>) -> Self {
        Self {
            src: source.as_bytes(),
            src_str: source,
            filename: filename.into(),
            pos: 0,
            line: 1,
            col: 1,
            interp_brace_stack: Vec::new(),
            interp_multiline_stack: Vec::new(),
            errors: Vec::new(),
        }
    }

    pub fn errors(&self) -> &[LexError] {
        &self.errors
    }

    pub fn has_errors(&self) -> bool {
        !self.errors.is_empty()
    }

    pub fn tokenize_all(&mut self) -> Vec<Token> {
        let mut out = Vec::with_capacity(self.src.len() / 5 + 8);
        loop {
            let tok = self.next_token();
            let done = tok.kind == TokenKind::EndOfFile;
            out.push(tok);
            if done {
                break;
            }
        }
        out
    }

    #[inline]
    fn is_at_end(&self) -> bool {
        self.pos >= self.src.len()
    }

    #[inline]
    fn peek(&self) -> u8 {
        self.peek_n(0)
    }

    #[inline]
    fn peek_n(&self, ahead: usize) -> u8 {
        self.src.get(self.pos + ahead).copied().unwrap_or(0)
    }

    #[inline]
    fn advance(&mut self) -> u8 {
        let c = self.src[self.pos];
        self.pos += 1;
        if c == b'\n' {
            self.line += 1;
            self.col = 1;
        } else {
            self.col += 1;
        }
        c
    }

    fn loc(&self, offset: usize, line: u32, col: u32) -> SourceLocation {
        SourceLocation {
            filename: self.filename.clone(),
            line,
            column: col,
            offset,
            length: self.pos.saturating_sub(offset),
        }
    }

    fn make_token(&self, kind: TokenKind, start_off: usize, line: u32, col: u32) -> Token {
        Token {
            kind,
            lexeme: self.src_str[start_off..self.pos].to_string(),
            loc: self.loc(start_off, line, col),
            ..Default::default()
        }
    }

    fn add_error(&mut self, loc: SourceLocation, message: impl Into<String>) {
        self.errors.push(LexError {
            loc,
            message: message.into(),
        });
    }

    fn skip_whitespace_and_comments(&mut self) {
        while !self.is_at_end() {
            let c = self.peek();
            if c.is_ascii_whitespace() {
                self.advance();
            } else if c == b'/' && self.peek_n(1) == b'/' {
                while !self.is_at_end() && self.peek() != b'\n' {
                    self.advance();
                }
            } else if c == b'/' && self.peek_n(1) == b'*' {
                let s_off = self.pos;
                let s_line = self.line;
                let s_col = self.col;
                self.advance();
                self.advance();
                while !self.is_at_end() && !(self.peek() == b'*' && self.peek_n(1) == b'/') {
                    self.advance();
                }
                if self.is_at_end() {
                    let loc = self.loc(s_off, s_line, s_col);
                    self.add_error(loc, "Unterminated block comment");
                    return;
                }
                self.advance();
                self.advance();
            } else {
                break;
            }
        }
    }

    fn lex_identifier_or_keyword(&mut self, start_off: usize, line: u32, col: u32) -> Token {
        while !self.is_at_end() && (self.peek().is_ascii_alphanumeric() || self.peek() == b'_') {
            self.advance();
        }
        let kind = lookup_keyword(&self.src_str[start_off..self.pos]);
        self.make_token(kind, start_off, line, col)
    }

    fn lex_number(&mut self, start_off: usize, line: u32, col: u32) -> Token {
        let mut is_float = false;
        let mut base = 10u32;
        let mut digits = String::with_capacity(24);

        let is_valid_suffix_after_underscore = |lex: &Lexer<'a>, rel: usize| -> bool {
            let p = lex.pos + rel;
            if p >= lex.src.len() {
                return false;
            }
            let first = lex.src[p];
            if !(first.is_ascii_alphabetic() || first == b'_') {
                return false;
            }
            let mut end = p;
            while end < lex.src.len() && (lex.src[end].is_ascii_alphanumeric() || lex.src[end] == b'_') {
                end += 1;
            }
            lookup_numeric_suffix(&lex.src_str[p..end]).is_some()
        };

        digits.push(self.src[start_off] as char);
        if self.src[start_off] == b'0' && (self.peek() == b'x' || self.peek() == b'X') {
            base = 16;
            self.advance();
            digits.clear();
            while !self.is_at_end() {
                let c = self.peek();
                if c.is_ascii_hexdigit() {
                    digits.push(self.advance() as char);
                } else if c == b'_'
                    && !is_valid_suffix_after_underscore(self, 1)
                    && self.peek_n(1).is_ascii_hexdigit()
                {
                    self.advance();
                } else {
                    break;
                }
            }
            if digits.is_empty() {
                let l = self.loc(start_off, line, col);
                self.add_error(l, "Expected at least one hexadecimal digit after '0x'");
            }
        } else if self.src[start_off] == b'0' && (self.peek() == b'b' || self.peek() == b'B') {
            base = 2;
            self.advance();
            digits.clear();
            while !self.is_at_end() {
                let c = self.peek();
                if c == b'0' || c == b'1' {
                    digits.push(self.advance() as char);
                } else if c == b'_'
                    && !is_valid_suffix_after_underscore(self, 1)
                    && (self.peek_n(1) == b'0' || self.peek_n(1) == b'1')
                {
                    self.advance();
                } else {
                    break;
                }
            }
            if digits.is_empty() {
                let l = self.loc(start_off, line, col);
                self.add_error(l, "Expected at least one binary digit after '0b'");
            }
        } else {
            while !self.is_at_end() {
                let c = self.peek();
                if c.is_ascii_digit() {
                    digits.push(self.advance() as char);
                } else if c == b'_' && self.peek_n(1).is_ascii_digit() {
                    self.advance();
                } else {
                    break;
                }
            }
            if self.peek() == b'.' && self.peek_n(1).is_ascii_digit() {
                is_float = true;
                digits.push(self.advance() as char);
                while !self.is_at_end() {
                    let c = self.peek();
                    if c.is_ascii_digit() {
                        digits.push(self.advance() as char);
                    } else if c == b'_' && self.peek_n(1).is_ascii_digit() {
                        self.advance();
                    } else {
                        break;
                    }
                }
            }
            if !self.is_at_end() && (self.peek() == b'e' || self.peek() == b'E') {
                let has_sign = self.peek_n(1) == b'+' || self.peek_n(1) == b'-';
                let after = if has_sign { self.peek_n(2) } else { self.peek_n(1) };
                if after.is_ascii_digit() {
                    is_float = true;
                    digits.push(self.advance() as char);
                    if has_sign {
                        digits.push(self.advance() as char);
                    }
                    while !self.is_at_end() {
                        let c = self.peek();
                        if c.is_ascii_digit() {
                            digits.push(self.advance() as char);
                        } else if c == b'_' && self.peek_n(1).is_ascii_digit() {
                            self.advance();
                        } else {
                            break;
                        }
                    }
                }
            }
        }

        let mut suffix_kind = TokenKind::EndOfFile;
        if !self.is_at_end() && (self.peek().is_ascii_alphabetic() || self.peek() == b'_') {
            let mut look = 0usize;
            if self.peek() == b'_' {
                look += 1;
            }
            let suf_start = look;
            while self.pos + look < self.src.len()
                && (self.src[self.pos + look].is_ascii_alphanumeric() || self.src[self.pos + look] == b'_')
            {
                look += 1;
            }
            if look > suf_start {
                if let Some(sk) = lookup_numeric_suffix(&self.src_str[self.pos + suf_start..self.pos + look]) {
                    suffix_kind = sk;
                    for _ in 0..look {
                        self.advance();
                    }
                }
            }
        }

        let suffix_is_float = matches!(suffix_kind, TokenKind::KwThasam32 | TokenKind::KwThasam64);
        if is_float && suffix_kind != TokenKind::EndOfFile && !suffix_is_float {
            let l = self.loc(start_off, line, col);
            self.add_error(l, "Integer type suffix cannot be applied to a floating-point literal");
        }
        let kind = if is_float || suffix_is_float {
            TokenKind::FloatLit
        } else {
            TokenKind::IntLit
        };
        let mut tok = self.make_token(kind, start_off, line, col);
        tok.suffix_kind = suffix_kind;
        if is_float {
            tok.float_val = digits.parse::<f64>().unwrap_or(0.0);
        } else {
            let val = if digits.is_empty() {
                0
            } else {
                match u64::from_str_radix(&digits, base) {
                    Ok(v) => v,
                    Err(_) => {
                        let l = self.loc(start_off, line, col);
                        self.add_error(l, "Integer literal overflows 64-bit unsigned range");
                        u64::MAX
                    }
                }
            };
            if suffix_is_float {
                tok.float_val = val as f64;
            } else {
                tok.int_val = val;
            }
        }
        tok
    }

    fn parse_escape(&mut self) -> u8 {
        if self.is_at_end() {
            return 0;
        }
        let esc = self.advance();
        match esc {
            b'n' => b'\n',
            b't' => b'\t',
            b'r' => b'\r',
            b'\\' => b'\\',
            b'\'' => b'\'',
            b'"' => b'"',
            b'{' => b'{',
            b'}' => b'}',
            b'0' => 0,
            b'x' => {
                let mut val = 0u8;
                for _ in 0..2 {
                    let h = self.peek();
                    if let Some(d) = (h as char).to_digit(16) {
                        val = (val << 4) | (d as u8);
                        self.advance();
                    } else {
                        break;
                    }
                }
                val
            }
            other => other,
        }
    }

    fn lex_string(
        &mut self,
        start_off: usize,
        line: u32,
        col: u32,
        is_continuation: bool,
        allow_interp: bool,
        is_multiline: bool,
        is_raw: bool,
    ) -> Token {
        let mut bytes: Vec<u8> = Vec::new();
        while !self.is_at_end() {
            if is_multiline {
                if self.peek() == b'"' && self.peek_n(1) == b'"' && self.peek_n(2) == b'"' {
                    break;
                }
            } else if self.peek() == b'"' || self.peek() == b'\n' {
                break;
            }
            if !is_raw && self.peek() == b'\\' {
                self.advance();
                bytes.push(self.parse_escape());
            } else if !is_raw && allow_interp && self.peek() == b'{' {
                self.advance();
                self.interp_brace_stack.push(0);
                self.interp_multiline_stack.push(is_multiline);
                let kind = if is_continuation {
                    TokenKind::InterpMid
                } else {
                    TokenKind::InterpStart
                };
                let mut tok = self.make_token(kind, start_off, line, col);
                tok.str_val = String::from_utf8_lossy(&bytes).into_owned();
                return tok;
            } else {
                bytes.push(self.advance());
            }
        }
        while is_multiline
            && self.peek() == b'"'
            && self.peek_n(1) == b'"'
            && self.peek_n(2) == b'"'
            && self.peek_n(3) == b'"'
        {
            bytes.push(self.advance());
        }
        if self.is_at_end() || (!is_multiline && self.peek() == b'\n') {
            let l = self.loc(start_off, line, col);
            self.add_error(l, "Unterminated string literal");
            return self.make_token(TokenKind::Invalid, start_off, line, col);
        }
        if is_multiline {
            self.advance();
            self.advance();
            self.advance();
        } else {
            self.advance();
        }
        let kind = if is_continuation {
            TokenKind::InterpEnd
        } else {
            TokenKind::StringLit
        };
        let mut tok = self.make_token(kind, start_off, line, col);
        tok.str_val = String::from_utf8_lossy(&bytes).into_owned();
        tok
    }

    fn lex_char(&mut self, start_off: usize, line: u32, col: u32) -> Token {
        if self.is_at_end() || self.peek() == b'\n' {
            let l = self.loc(start_off, line, col);
            self.add_error(l, "Unterminated character literal");
            return self.make_token(TokenKind::Invalid, start_off, line, col);
        }
        if self.peek() == b'\'' {
            self.advance();
            let l = self.loc(start_off, line, col);
            self.add_error(l, "Empty character literal");
            return self.make_token(TokenKind::Invalid, start_off, line, col);
        }
        let ch = if self.peek() == b'\\' {
            self.advance();
            self.parse_escape() as char
        } else {
            self.advance() as char
        };
        if self.is_at_end() || self.peek() != b'\'' {
            let l = self.loc(start_off, line, col);
            self.add_error(l, "Unterminated character literal");
            while !self.is_at_end() && self.peek() != b'\'' && self.peek() != b'\n' {
                self.advance();
            }
            if self.peek() == b'\'' {
                self.advance();
            }
            return self.make_token(TokenKind::Invalid, start_off, line, col);
        }
        self.advance();
        let mut tok = self.make_token(TokenKind::CharLit, start_off, line, col);
        tok.char_val = ch;
        tok
    }

    pub fn next_token(&mut self) -> Token {
        self.skip_whitespace_and_comments();
        if self.is_at_end() {
            if !self.interp_brace_stack.is_empty() {
                self.interp_brace_stack.clear();
                self.interp_multiline_stack.clear();
                let l = SourceLocation {
                    filename: self.filename.clone(),
                    line: self.line,
                    column: self.col,
                    offset: self.pos,
                    length: 0,
                };
                self.add_error(l, "Unterminated string interpolation before end of file");
            }
            return Token {
                kind: TokenKind::EndOfFile,
                loc: SourceLocation {
                    filename: self.filename.clone(),
                    line: self.line,
                    column: self.col,
                    offset: self.pos,
                    length: 0,
                },
                ..Default::default()
            };
        }

        let start_off = self.pos;
        let start_line = self.line;
        let start_col = self.col;
        let c = self.advance();

        if c == b'r' && self.peek() == b'"' {
            self.advance();
            if self.peek() == b'"' && self.peek_n(1) == b'"' {
                self.advance();
                self.advance();
                return self.lex_string(start_off, start_line, start_col, false, false, true, true);
            }
            return self.lex_string(start_off, start_line, start_col, false, false, false, true);
        }
        if c.is_ascii_alphabetic() || c == b'_' {
            return self.lex_identifier_or_keyword(start_off, start_line, start_col);
        }
        if c.is_ascii_digit() {
            return self.lex_number(start_off, start_line, start_col);
        }
        if c == b'"' {
            if self.peek() == b'"' && self.peek_n(1) == b'"' {
                self.advance();
                self.advance();
                return self.lex_string(start_off, start_line, start_col, false, false, true, false);
            }
            return self.lex_string(start_off, start_line, start_col, false, false, false, false);
        }
        if c == b'$' && self.peek() == b'"' {
            self.advance();
            if self.peek() == b'"' && self.peek_n(1) == b'"' {
                self.advance();
                self.advance();
                return self.lex_string(start_off, start_line, start_col, false, true, true, false);
            }
            return self.lex_string(start_off, start_line, start_col, false, true, false, false);
        }
        if c == b'\'' {
            return self.lex_char(start_off, start_line, start_col);
        }

        match c {
            b'(' => self.make_token(TokenKind::LParen, start_off, start_line, start_col),
            b')' => self.make_token(TokenKind::RParen, start_off, start_line, start_col),
            b'{' => {
                if let Some(last) = self.interp_brace_stack.last_mut() {
                    *last += 1;
                }
                self.make_token(TokenKind::LBrace, start_off, start_line, start_col)
            }
            b'}' => {
                if let Some(&0) = self.interp_brace_stack.last() {
                    self.interp_brace_stack.pop();
                    let is_ml = self.interp_multiline_stack.pop().unwrap_or(false);
                    return self.lex_string(start_off, start_line, start_col, true, true, is_ml, false);
                }
                if let Some(last) = self.interp_brace_stack.last_mut() {
                    *last -= 1;
                }
                self.make_token(TokenKind::RBrace, start_off, start_line, start_col)
            }
            b'[' => self.make_token(TokenKind::LBracket, start_off, start_line, start_col),
            b']' => self.make_token(TokenKind::RBracket, start_off, start_line, start_col),
            b';' => self.make_token(TokenKind::Semicolon, start_off, start_line, start_col),
            b',' => self.make_token(TokenKind::Comma, start_off, start_line, start_col),
            b'.' => {
                if self.peek() == b'.' && self.peek_n(1) == b'.' {
                    self.advance();
                    self.advance();
                    self.make_token(TokenKind::Ellipsis, start_off, start_line, start_col)
                } else if self.peek() == b'.' {
                    self.advance();
                    self.make_token(TokenKind::DotDot, start_off, start_line, start_col)
                } else {
                    self.make_token(TokenKind::Dot, start_off, start_line, start_col)
                }
            }
            b'@' => self.make_token(TokenKind::At, start_off, start_line, start_col),
            b'^' => self.make_token(TokenKind::Caret, start_off, start_line, start_col),
            b'$' => self.make_token(TokenKind::Dollar, start_off, start_line, start_col),
            b'?' => {
                if self.peek() == b'?' {
                    self.advance();
                    self.make_token(TokenKind::QuestionQuestion, start_off, start_line, start_col)
                } else {
                    self.make_token(TokenKind::Question, start_off, start_line, start_col)
                }
            }
            b':' => {
                if self.peek() == b'=' {
                    self.advance();
                    self.make_token(TokenKind::ColonEq, start_off, start_line, start_col)
                } else {
                    self.make_token(TokenKind::Colon, start_off, start_line, start_col)
                }
            }
            b'=' => {
                if self.peek() == b'=' {
                    self.advance();
                    self.make_token(TokenKind::EqEq, start_off, start_line, start_col)
                } else if self.peek() == b'>' {
                    self.advance();
                    self.make_token(TokenKind::FatArrow, start_off, start_line, start_col)
                } else {
                    self.make_token(TokenKind::Eq, start_off, start_line, start_col)
                }
            }
            b'!' => {
                if self.peek() == b'=' {
                    self.advance();
                    self.make_token(TokenKind::BangEq, start_off, start_line, start_col)
                } else {
                    self.make_token(TokenKind::Bang, start_off, start_line, start_col)
                }
            }
            b'<' => {
                if self.peek() == b'=' {
                    self.advance();
                    self.make_token(TokenKind::LtEq, start_off, start_line, start_col)
                } else if self.peek() == b'<' {
                    self.advance();
                    self.make_token(TokenKind::Shl, start_off, start_line, start_col)
                } else {
                    self.make_token(TokenKind::Lt, start_off, start_line, start_col)
                }
            }
            b'>' => {
                if self.peek() == b'=' {
                    self.advance();
                    self.make_token(TokenKind::GtEq, start_off, start_line, start_col)
                } else if self.peek() == b'>' {
                    self.advance();
                    self.make_token(TokenKind::Shr, start_off, start_line, start_col)
                } else {
                    self.make_token(TokenKind::Gt, start_off, start_line, start_col)
                }
            }
            b'+' => {
                if self.peek() == b'=' {
                    self.advance();
                    self.make_token(TokenKind::PlusEq, start_off, start_line, start_col)
                } else {
                    self.make_token(TokenKind::Plus, start_off, start_line, start_col)
                }
            }
            b'-' => {
                if self.peek() == b'=' {
                    self.advance();
                    self.make_token(TokenKind::MinusEq, start_off, start_line, start_col)
                } else {
                    self.make_token(TokenKind::Minus, start_off, start_line, start_col)
                }
            }
            b'*' => {
                if self.peek() == b'=' {
                    self.advance();
                    self.make_token(TokenKind::StarEq, start_off, start_line, start_col)
                } else {
                    self.make_token(TokenKind::Star, start_off, start_line, start_col)
                }
            }
            b'/' => {
                if self.peek() == b'=' {
                    self.advance();
                    self.make_token(TokenKind::SlashEq, start_off, start_line, start_col)
                } else {
                    self.make_token(TokenKind::Slash, start_off, start_line, start_col)
                }
            }
            b'%' => {
                if self.peek() == b'=' {
                    self.advance();
                    self.make_token(TokenKind::PercentEq, start_off, start_line, start_col)
                } else {
                    self.make_token(TokenKind::Percent, start_off, start_line, start_col)
                }
            }
            b'~' => self.make_token(TokenKind::Tilde, start_off, start_line, start_col),
            b'&' => {
                if self.peek() == b'&' {
                    self.advance();
                    self.make_token(TokenKind::AmpAmp, start_off, start_line, start_col)
                } else {
                    self.make_token(TokenKind::Amp, start_off, start_line, start_col)
                }
            }
            b'|' => {
                if self.peek() == b'|' {
                    self.advance();
                    self.make_token(TokenKind::PipePipe, start_off, start_line, start_col)
                } else if self.peek() == b'>' {
                    self.advance();
                    self.make_token(TokenKind::PipeGt, start_off, start_line, start_col)
                } else {
                    self.make_token(TokenKind::Pipe, start_off, start_line, start_col)
                }
            }
            other => {
                let l = self.loc(start_off, start_line, start_col);
                self.add_error(l, format!("Unexpected character '{}'", other as char));
                self.make_token(TokenKind::Invalid, start_off, start_line, start_col)
            }
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn lex_numbers_suffixes_and_errors() {
        let mut lex = Lexer::new("1_000_000u64 0x10_f32 1ef32 0x 0b ''", "<t>");
        let toks = lex.tokenize_all();
        assert_eq!(toks[0].kind, TokenKind::IntLit);
        assert_eq!(toks[0].int_val, 1_000_000);
        assert_eq!(toks[0].suffix_kind, TokenKind::KwUen64);
        assert_eq!(toks[1].kind, TokenKind::FloatLit);
        assert_eq!(toks[1].float_val, 16.0);
        assert_eq!(toks[1].suffix_kind, TokenKind::KwThasam32);
        // 1ef32 is int 1 + ident ef32 (NOT float 1.0f32!)
        assert_eq!(toks[2].kind, TokenKind::IntLit);
        assert_eq!(toks[2].int_val, 1);
        assert_eq!(toks[3].kind, TokenKind::Ident);
        assert_eq!(toks[3].lexeme, "ef32");
        assert!(lex.has_errors());
        assert_eq!(lex.errors().len(), 3); // 0x, 0b, ''
    }

    #[test]
    fn lex_raw_and_multiline_strings() {
        let mut lex = Lexer::new("r\"a\\b\" \"\"\"hi\"\"\"\" $\"x={1 + 2}\"", "<t>");
        let toks = lex.tokenize_all();
        assert!(!lex.has_errors());
        assert_eq!(toks[0].str_val, "a\\b");
        assert_eq!(toks[1].str_val, "hi\"");
        assert_eq!(toks[2].kind, TokenKind::InterpStart);
        assert_eq!(toks[2].str_val, "x=");
    }
}
