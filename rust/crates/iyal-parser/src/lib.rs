use iyal_ast::*;
use std::collections::HashMap;

#[derive(Clone, Debug)]
pub struct ParseError {
    pub loc: SourceLocation,
    pub message: String,
    pub hint: String,
}

pub struct Parser {
    tokens: Vec<Token>,
    pos: usize,
    errors: Vec<ParseError>,
    suppress_struct_lit: bool,
    in_pattern_context: bool,
    pending_gt: usize,
    ternary_then_depth: usize,
}

type PResult<T> = Result<T, ()>;

impl Parser {
    pub fn new(tokens: Vec<Token>) -> Self {
        Self {
            tokens,
            pos: 0,
            errors: Vec::new(),
            suppress_struct_lit: false,
            in_pattern_context: false,
            pending_gt: 0,
            ternary_then_depth: 0,
        }
    }

    pub fn errors(&self) -> &[ParseError] {
        &self.errors
    }

    pub fn has_errors(&self) -> bool {
        !self.errors.is_empty()
    }

    fn peek(&self) -> &Token {
        self.peek_n(0)
    }

    fn peek_n(&self, offset: usize) -> &Token {
        static EOF_TOK: std::sync::OnceLock<Token> = std::sync::OnceLock::new();
        let eof = EOF_TOK.get_or_init(|| Token {
            kind: TokenKind::EndOfFile,
            ..Default::default()
        });
        self.tokens.get(self.pos + offset).unwrap_or(eof)
    }

    fn previous(&self) -> &Token {
        if self.pos == 0 {
            self.peek()
        } else {
            &self.tokens[self.pos - 1]
        }
    }

    fn is_at_end(&self) -> bool {
        self.peek().kind == TokenKind::EndOfFile
    }

    fn check(&self, kind: TokenKind) -> bool {
        !self.is_at_end() && self.peek().kind == kind
    }

    fn advance(&mut self) -> &Token {
        if !self.is_at_end() {
            self.pos += 1;
        }
        self.previous()
    }

    fn match_tok(&mut self, kind: TokenKind) -> bool {
        if self.check(kind) {
            self.advance();
            true
        } else {
            false
        }
    }

    fn report_error(&mut self, loc: SourceLocation, message: impl Into<String>, hint: impl Into<String>) {
        self.errors.push(ParseError {
            loc,
            message: message.into(),
            hint: hint.into(),
        });
    }

    fn expect(&mut self, kind: TokenKind, message: &str) -> PResult<Token> {
        if self.check(kind) {
            Ok(self.advance().clone())
        } else {
            let loc = self.peek().loc.clone();
            let found = self.peek().lexeme.clone();
            let hint = if self.check(TokenKind::KwThoguppu) {
                "'thoguppu' module declaration must appear at the top of the file".to_string()
            } else if found.is_empty() {
                String::new()
            } else {
                format!("Found '{}' here", found)
            };
            self.report_error(loc, message, hint);
            Err(())
        }
    }

    fn synchronize_top_level(&mut self) {
        self.pending_gt = 0;
        if !self.is_at_end() {
            self.advance();
        }
        while !self.is_at_end() {
            match self.peek().kind {
                TokenKind::KwSeyal
                | TokenKind::KwVagai
                | TokenKind::KwMaradha
                | TokenKind::KwVeliyil
                | TokenKind::KwSerku
                | TokenKind::KwVirivu
                | TokenKind::KwSothanai
                | TokenKind::At => return,
                _ => {
                    self.advance();
                }
            }
        }
    }

    fn synchronize(&mut self) {
        self.advance();
        while !self.is_at_end() {
            if self.previous().kind == TokenKind::Semicolon {
                return;
            }
            match self.peek().kind {
                TokenKind::KwSeyal
                | TokenKind::KwEdu
                | TokenKind::KwMaradha
                | TokenKind::KwVagai
                | TokenKind::KwThiruppu
                | TokenKind::KwVarai
                | TokenKind::KwSei
                | TokenKind::KwOvvoru
                | TokenKind::KwOvvondraga
                | TokenKind::KwPoruthu
                | TokenKind::RBrace => return,
                _ => {
                    self.advance();
                }
            }
        }
    }

    pub fn parse_program(&mut self) -> Program {
        let mut prog = Program::default();

        // Optional module header: `thoguppu name;` or `veliyil ["C"] thoguppu name;`
        if self.check(TokenKind::KwThoguppu)
            || (self.check(TokenKind::KwVeliyil)
                && (self.peek_n(1).kind == TokenKind::KwThoguppu
                    || (self.peek_n(1).kind == TokenKind::StringLit
                        && self.peek_n(2).kind == TokenKind::KwThoguppu)))
        {
            let mod_loc = self.peek().loc.clone();
            prog.module_loc = mod_loc;
            if self.match_tok(TokenKind::KwVeliyil) {
                if self.check(TokenKind::StringLit) {
                    let abi = self.advance().str_val.clone();
                    if !abi.eq_ignore_ascii_case("C") {
                        let l = self.previous().loc.clone();
                        self.report_error(l, format!("Unsupported FFI module ABI '\"{}\"'", abi), "");
                    }
                    prog.extern_abi = abi;
                }
                prog.is_extern_module = true;
            }
            if self.expect(TokenKind::KwThoguppu, "Expected 'thoguppu'").is_ok() {
                if matches!(
                    self.peek().kind,
                    TokenKind::Ident | TokenKind::KwSorgal | TokenKind::KwPattiyal
                ) {
                    prog.module_name = self.advance().lexeme.clone();
                    if self.expect(TokenKind::Semicolon, "Expected ';' after 'thoguppu' declaration").is_ok() {
                        prog.is_module = true;
                    }
                } else {
                    let l = self.peek().loc.clone();
                    self.report_error(l, "Expected module name after 'thoguppu'", "");
                }
            }
        }

        while !self.is_at_end() {
            if prog.is_extern_module {
                let loc = self.peek().loc.clone();
                let saved = self.pos;
                let mut is_public = true;
                if self.match_tok(TokenKind::KwPothu) {
                    is_public = true;
                } else if self.match_tok(TokenKind::KwThani) {
                    is_public = false;
                }
                if matches!(
                    self.peek().kind,
                    TokenKind::At | TokenKind::KwVagai | TokenKind::KwMaradha | TokenKind::KwSerku
                ) {
                    self.pos = saved;
                    let before = prog.declarations.len();
                    if self.parse_top_level_into(&mut prog.declarations).is_err() {
                        prog.declarations.truncate(before);
                        self.synchronize_top_level();
                    }
                } else if self.check(TokenKind::KwVeliyil) {
                    if self.parse_extern_decl_into(&mut prog.declarations, is_public).is_err() {
                        self.synchronize_top_level();
                    }
                } else {
                    match self.parse_extern_signature("C", loc, is_public, false) {
                        Ok(ext) => prog.declarations.push(Stmt::Extern(ext)),
                        Err(_) => self.synchronize_top_level(),
                    }
                }
            } else {
                let before = prog.declarations.len();
                if self.parse_top_level_into(&mut prog.declarations).is_err() {
                    self.synchronize_top_level();
                } else if prog.is_module {
                    for s in &prog.declarations[before..] {
                        if let Stmt::Func(fn_decl) = s {
                            if fn_decl.name == "thodakkam" {
                                self.report_error(
                                    fn_decl.loc.clone(),
                                    format!("Module '{}' cannot define 'thodakkam' entry point", prog.module_name),
                                    "",
                                );
                            }
                        }
                    }
                }
            }
        }

        prog
    }

    fn set_target_filters(stmt: &mut Stmt, os: &str, arch: &str) {
        match stmt {
            Stmt::Func(f) => {
                f.target_os_filter = os.to_string();
                f.target_arch_filter = arch.to_string();
            }
            Stmt::Struct(s) => {
                s.target_os_filter = os.to_string();
                s.target_arch_filter = arch.to_string();
            }
            Stmt::Enum(e) => {
                e.target_os_filter = os.to_string();
                e.target_arch_filter = arch.to_string();
            }
            Stmt::Class(c) => {
                c.target_os_filter = os.to_string();
                c.target_arch_filter = arch.to_string();
            }
            Stmt::Interface(i) => {
                i.target_os_filter = os.to_string();
                i.target_arch_filter = arch.to_string();
            }
            Stmt::TypeAlias(t) => {
                t.target_os_filter = os.to_string();
                t.target_arch_filter = arch.to_string();
            }
            Stmt::ExtBlock(e) => {
                e.target_os_filter = os.to_string();
                e.target_arch_filter = arch.to_string();
            }
            Stmt::Extern(e) => {
                e.target_os_filter = os.to_string();
                e.target_arch_filter = arch.to_string();
            }
            Stmt::Import(i) => {
                i.target_os_filter = os.to_string();
                i.target_arch_filter = arch.to_string();
            }
            Stmt::VarDecl(v) => {
                v.target_os_filter = os.to_string();
                v.target_arch_filter = arch.to_string();
            }
            Stmt::Test {
                target_os_filter,
                target_arch_filter,
                ..
            }
            | Stmt::GlobalAsm {
                target_os_filter,
                target_arch_filter,
                ..
            } => {
                *target_os_filter = os.to_string();
                *target_arch_filter = arch.to_string();
            }
            _ => {}
        }
    }

    fn parse_top_level_into(&mut self, out: &mut Vec<Stmt>) -> PResult<()> {
        let mut is_packed = false;
        let mut is_inline = false;
        let mut is_noinline = false;
        let mut is_export_c = false;
        let mut is_naked = false;
        let mut alignment = 0u32;
        let mut target_os_filter = String::new();
        let mut target_arch_filter = String::new();

        while self.check(TokenKind::At) && self.peek_n(1).kind == TokenKind::Ident {
            self.advance(); // '@'
            let attr = self.advance().clone();
            match attr.lexeme.as_str() {
                "packed" => is_packed = true,
                "inline" => is_inline = true,
                "noinline" => is_noinline = true,
                "export_c" => is_export_c = true,
                "naked" => is_naked = true,
                "align" => {
                    self.expect(TokenKind::LParen, "Expected '(' after '@align'")?;
                    let val_tok = self.expect(TokenKind::IntLit, "Expected alignment integer in '@align(N)'")?;
                    alignment = val_tok.int_val as u32;
                    self.expect(TokenKind::RParen, "Expected ')' after '@align' value")?;
                }
                "target" => {
                    self.expect(TokenKind::LParen, "Expected '(' after '@target'")?;
                    let val_tok = self.expect(TokenKind::StringLit, "Expected target OS string")?;
                    target_os_filter = val_tok.str_val;
                    self.expect(TokenKind::RParen, "Expected ')' after '@target' value")?;
                }
                "target_arch" => {
                    self.expect(TokenKind::LParen, "Expected '(' after '@target_arch'")?;
                    let val_tok = self.expect(TokenKind::StringLit, "Expected target arch string")?;
                    target_arch_filter = val_tok.str_val;
                    self.expect(TokenKind::RParen, "Expected ')' after '@target_arch' value")?;
                }
                _ => {
                    self.report_error(attr.loc, format!("Unknown compiler attribute '@{}'", attr.lexeme), "");
                }
            }
        }

        let mut is_public = true;
        let mut has_vis_mod = false;
        let mut is_pothu_mod = false;
        if self.match_tok(TokenKind::KwPothu) {
            has_vis_mod = true;
            is_pothu_mod = true;
        } else if self.match_tok(TokenKind::KwThani) {
            has_vis_mod = true;
            is_public = false;
        }

        if self.check(TokenKind::KwSerku) {
            let mut imp = self.parse_import_decl()?;
            if is_pothu_mod {
                imp.is_reexport = true;
            }
            imp.target_os_filter = target_os_filter;
            imp.target_arch_filter = target_arch_filter;
            out.push(Stmt::Import(imp));
            return Ok(());
        }
        if self.check(TokenKind::KwVeliyil) {
            let before = out.len();
            self.parse_extern_decl_into(out, is_public)?;
            for s in &mut out[before..] {
                Self::set_target_filters(s, &target_os_filter, &target_arch_filter);
            }
            return Ok(());
        }
        if self.check(TokenKind::KwSeyal) {
            let mut fn_decl = self.parse_func_decl(is_public)?;
            fn_decl.is_inline = is_inline;
            fn_decl.is_noinline = is_noinline;
            fn_decl.is_export_c = is_export_c;
            fn_decl.is_naked = is_naked;
            fn_decl.target_os_filter = target_os_filter;
            fn_decl.target_arch_filter = target_arch_filter;
            out.push(Stmt::Func(fn_decl));
            return Ok(());
        }
        if self.check(TokenKind::KwVagai) {
            let mut td = self.parse_type_decl(is_public)?;
            match &mut td {
                Stmt::Struct(s) => {
                    s.is_packed = is_packed;
                    s.alignment = alignment;
                }
                Stmt::Class(c) => {
                    c.is_packed = is_packed;
                    c.alignment = alignment;
                }
                _ => {}
            }
            Self::set_target_filters(&mut td, &target_os_filter, &target_arch_filter);
            out.push(td);
            return Ok(());
        }
        if self.check(TokenKind::KwMaradha) && self.peek_n(1).kind == TokenKind::KwSeyal {
            self.advance();
            let mut fn_decl = self.parse_func_decl(is_public)?;
            fn_decl.is_inline = is_inline;
            fn_decl.is_noinline = is_noinline;
            fn_decl.is_export_c = is_export_c;
            fn_decl.is_const = true;
            fn_decl.target_os_filter = target_os_filter;
            fn_decl.target_arch_filter = target_arch_filter;
            out.push(Stmt::Func(fn_decl));
            return Ok(());
        }
        if self.check(TokenKind::KwMaradha) {
            let mut vd = self.parse_var_decl(true)?;
            vd.is_public = is_public;
            vd.target_os_filter = target_os_filter;
            vd.target_arch_filter = target_arch_filter;
            out.push(Stmt::VarDecl(vd));
            return Ok(());
        }
        if self.check(TokenKind::KwVirivu) {
            let mut extb = self.parse_ext_block_decl(is_public)?;
            extb.target_os_filter = target_os_filter;
            extb.target_arch_filter = target_arch_filter;
            out.push(Stmt::ExtBlock(extb));
            return Ok(());
        }
        if self.check(TokenKind::Ident)
            && self.peek_n(1).kind == TokenKind::Bang
            && self.peek_n(2).kind == TokenKind::LParen
            && matches!(
                self.peek().lexeme.as_str(),
                "asm_global" | "asm_global_intel" | "asm" | "asm_intel"
            )
        {
            let name_tok = self.advance().clone();
            self.advance(); // '!'
            self.advance(); // '('
            let code_tok = self.expect(TokenKind::StringLit, "Expected assembly string literal")?;
            self.expect(TokenKind::RParen, "Expected ')' after assembly string")?;
            self.match_tok(TokenKind::Semicolon);
            out.push(Stmt::GlobalAsm {
                loc: name_tok.loc,
                code: code_tok.str_val,
                is_intel: name_tok.lexeme == "asm_global_intel" || name_tok.lexeme == "asm_intel",
                target_os_filter,
                target_arch_filter,
            });
            return Ok(());
        }
        if !has_vis_mod && self.match_tok(TokenKind::KwSothanai) {
            let loc = self.previous().loc.clone();
            let name_tok = self.expect(TokenKind::StringLit, "Expected test name string after 'sothanai'")?;
            let body = self.parse_block()?;
            out.push(Stmt::Test {
                loc,
                name: name_tok.str_val,
                body,
                target_os_filter,
                target_arch_filter,
            });
            return Ok(());
        }

        let loc = self.peek().loc.clone();
        self.report_error(
            loc,
            "Expected top-level declaration ('seyal', 'vagai', 'maradha', 'veliyil', or 'serku')",
            "Wrap executable statements inside 'seyal thodakkam() : en64 { ... }'",
        );
        Err(())
    }

    fn parse_import_decl(&mut self) -> PResult<ImportDecl> {
        let loc = self.expect(TokenKind::KwSerku, "Expected 'serku'")?.loc;
        let mut imp = ImportDecl {
            loc,
            path: String::new(),
            alias: String::new(),
            items: Vec::new(),
            item_specs: Vec::new(),
            is_string_path: false,
            is_reexport: false,
            target_os_filter: String::new(),
            target_arch_filter: String::new(),
        };

        if self.check(TokenKind::Ident) && self.peek_n(1).kind == TokenKind::KwAaga {
            imp.alias = self.advance().lexeme.clone();
            self.advance(); // 'aaga'
        }
        if self.check(TokenKind::StringLit) {
            imp.path = self.advance().str_val.clone();
            imp.is_string_path = true;
        } else {
            let first = self.parse_module_segment_name()?;
            let mut full = first;
            while self.match_tok(TokenKind::Dot) {
                full.push('.');
                full.push_str(&self.parse_module_segment_name()?);
            }
            imp.path = full;
        }
        if self.match_tok(TokenKind::LBrace) {
            while !self.check(TokenKind::RBrace) && !self.is_at_end() {
                let item_tok = self.expect(TokenKind::Ident, "Expected imported symbol name")?;
                let mut alias = String::new();
                if self.match_tok(TokenKind::KwAaga) {
                    alias = self.expect(TokenKind::Ident, "Expected symbol alias after 'aaga'")?.lexeme;
                }
                let final_name = if alias.is_empty() {
                    item_tok.lexeme.clone()
                } else {
                    alias.clone()
                };
                imp.items.push(final_name);
                imp.item_specs.push(ImportItemSpec {
                    loc: item_tok.loc,
                    name: item_tok.lexeme,
                    alias,
                });
                if !self.match_tok(TokenKind::Comma) {
                    break;
                }
            }
            self.expect(TokenKind::RBrace, "Expected '}' after import list")?;
        }
        self.expect(TokenKind::Semicolon, "Expected ';' after 'serku' import declaration")?;
        Ok(imp)
    }

    fn parse_module_segment_name(&mut self) -> PResult<String> {
        if matches!(
            self.peek().kind,
            TokenKind::Ident | TokenKind::KwSorgal | TokenKind::KwPattiyal
        ) {
            Ok(self.advance().lexeme.clone())
        } else {
            let loc = self.peek().loc.clone();
            self.report_error(loc, "Expected module name after 'serku'", "");
            Err(())
        }
    }

    fn parse_extern_decl_into(&mut self, out: &mut Vec<Stmt>, is_public: bool) -> PResult<()> {
        let loc = self.expect(TokenKind::KwVeliyil, "Expected 'veliyil'")?.loc;
        let mut abi = "C".to_string();
        if self.check(TokenKind::StringLit) {
            abi = self.advance().str_val.clone();
        }
        if self.match_tok(TokenKind::LBrace) {
            while !self.check(TokenKind::RBrace) && !self.is_at_end() {
                let sig_loc = self.peek().loc.clone();
                let mut mem_pub = is_public;
                if self.match_tok(TokenKind::KwPothu) {
                    mem_pub = true;
                } else if self.match_tok(TokenKind::KwThani) {
                    mem_pub = false;
                }
                let ext = self.parse_extern_signature(&abi, sig_loc, mem_pub, false)?;
                out.push(Stmt::Extern(ext));
            }
            self.expect(TokenKind::RBrace, "Expected '}' at end of 'veliyil' extern block")?;
            return Ok(());
        }
        let ext = self.parse_extern_signature(&abi, loc, is_public, true)?;
        out.push(Stmt::Extern(ext));
        Ok(())
    }

    fn parse_extern_signature(
        &mut self,
        abi: &str,
        loc: SourceLocation,
        is_public: bool,
        require_seyal: bool,
    ) -> PResult<ExternDecl> {
        let mut alias_name = String::new();
        if self.check(TokenKind::Ident) && self.peek_n(1).kind == TokenKind::Eq {
            alias_name = self.advance().lexeme.clone();
            self.advance(); // '='
        }
        if require_seyal {
            self.expect(TokenKind::KwSeyal, "Expected 'seyal' in external declaration")?;
        } else {
            self.match_tok(TokenKind::KwSeyal);
        }
        let cname_tok = self.expect(TokenKind::Ident, "Expected external function name")?;
        self.expect(TokenKind::LParen, "Expected '(' in extern declaration")?;
        let mut params = Vec::new();
        let mut is_variadic = false;
        if !self.check(TokenKind::RParen) {
            loop {
                if self.match_tok(TokenKind::Ellipsis) {
                    is_variadic = true;
                    break;
                }
                if self.check(TokenKind::RParen) {
                    break;
                }
                let p_tok = self.expect(TokenKind::Ident, "Expected extern parameter name")?;
                self.expect(TokenKind::Colon, "Expected ':' after parameter name")?;
                let p_ty = self.parse_type()?;
                params.push(Param {
                    loc: p_tok.loc,
                    name: p_tok.lexeme,
                    param_type: p_ty,
                    default_value: None,
                });
                if !self.match_tok(TokenKind::Comma) {
                    break;
                }
            }
        }
        self.expect(TokenKind::RParen, "Expected ')' after extern parameter list")?;
        let return_type = if self.match_tok(TokenKind::Colon) {
            Some(self.parse_type()?)
        } else {
            None
        };
        self.expect(TokenKind::Semicolon, "Expected ';' after extern declaration")?;
        let link_name = if alias_name.is_empty() {
            String::new()
        } else {
            cname_tok.lexeme.clone()
        };
        let exposed = if alias_name.is_empty() {
            cname_tok.lexeme
        } else {
            alias_name
        };
        Ok(ExternDecl {
            loc,
            name: exposed,
            link_name,
            abi: abi.to_string(),
            params,
            is_variadic,
            return_type,
            is_public,
            target_os_filter: String::new(),
            target_arch_filter: String::new(),
        })
    }

    fn parse_type_param_list(&mut self) -> PResult<(Vec<String>, HashMap<String, Vec<String>>)> {
        let mut tps = Vec::new();
        let mut bounds_map = HashMap::new();
        if !self.match_tok(TokenKind::Lt) {
            return Ok((tps, bounds_map));
        }
        loop {
            let tp = self.expect(TokenKind::Ident, "Expected generic type parameter name")?;
            let tp_name = tp.lexeme;
            tps.push(tp_name.clone());
            if self.match_tok(TokenKind::Colon) {
                let mut bounds = Vec::new();
                loop {
                    let b = self.expect(TokenKind::Ident, "Expected interface constraint name")?;
                    bounds.push(b.lexeme);
                    if !self.match_tok(TokenKind::Plus) {
                        break;
                    }
                }
                bounds_map.insert(tp_name, bounds);
            }
            if !self.match_tok(TokenKind::Comma) {
                break;
            }
        }
        self.expect_closing_angle("Expected '>' after generic type parameters")?;
        Ok((tps, bounds_map))
    }

    fn expect_closing_angle(&mut self, msg: &str) -> PResult<()> {
        if self.pending_gt > 0 {
            self.pending_gt -= 1;
            return Ok(());
        }
        if self.match_tok(TokenKind::Gt) {
            return Ok(());
        }
        if self.match_tok(TokenKind::Shr) {
            self.pending_gt += 1;
            return Ok(());
        }
        let loc = self.peek().loc.clone();
        self.report_error(loc, msg, "");
        Err(())
    }

    fn looks_like_type_arg_list(&self) -> bool {
        if !self.check(TokenKind::Lt) {
            return false;
        }
        let mut angle_d: i32 = 1;
        let mut paren_d: i32 = 0;
        let mut brack_d: i32 = 0;
        let mut i = 1usize;
        loop {
            let k = self.peek_n(i).kind;
            if k == TokenKind::EndOfFile {
                return false;
            }
            if paren_d == 0 && brack_d == 0 {
                match k {
                    TokenKind::Lt => {
                        angle_d += 1;
                        i += 1;
                        continue;
                    }
                    TokenKind::Gt => {
                        angle_d -= 1;
                        if angle_d == 0 {
                            let after = self.peek_n(i + 1).kind;
                            return matches!(
                                after,
                                TokenKind::LParen | TokenKind::LBrace | TokenKind::Dot
                            );
                        }
                        i += 1;
                        continue;
                    }
                    TokenKind::Shr => {
                        angle_d -= 2;
                        if angle_d == 0 {
                            let after = self.peek_n(i + 1).kind;
                            return matches!(
                                after,
                                TokenKind::LParen | TokenKind::LBrace | TokenKind::Dot
                            );
                        }
                        if angle_d < 0 {
                            return false;
                        }
                        i += 1;
                        continue;
                    }
                    TokenKind::Semicolon
                    | TokenKind::LBrace
                    | TokenKind::RBrace
                    | TokenKind::RParen
                    | TokenKind::RBracket
                    | TokenKind::Eq
                    | TokenKind::ColonEq
                    | TokenKind::AmpAmp
                    | TokenKind::PipePipe
                    | TokenKind::EqEq
                    | TokenKind::BangEq
                    | TokenKind::LtEq
                    | TokenKind::GtEq => return false,
                    _ => {}
                }
            }
            match k {
                TokenKind::LParen => paren_d += 1,
                TokenKind::RParen => {
                    if paren_d > 0 {
                        paren_d -= 1;
                    } else {
                        return false;
                    }
                }
                TokenKind::LBracket => brack_d += 1,
                TokenKind::RBracket => {
                    if brack_d > 0 {
                        brack_d -= 1;
                    } else {
                        return false;
                    }
                }
                _ => {}
            }
            i += 1;
        }
    }

    fn try_parse_type_arg_list(&mut self) -> Vec<TypeNode> {
        if !self.looks_like_type_arg_list() {
            return Vec::new();
        }
        let saved_pos = self.pos;
        let saved_errs = self.errors.len();
        let saved_gt = self.pending_gt;
        self.advance(); // '<'
        let mut args = Vec::new();
        loop {
            match self.parse_type() {
                Ok(t) => args.push(t),
                Err(_) => {
                    self.pos = saved_pos;
                    self.errors.truncate(saved_errs);
                    self.pending_gt = saved_gt;
                    return Vec::new();
                }
            }
            if !self.match_tok(TokenKind::Comma) {
                break;
            }
        }
        if self.expect_closing_angle("Expected '>'").is_err()
            || self.pending_gt != saved_gt
            || (!self.check(TokenKind::LParen)
                && !self.check(TokenKind::LBrace)
                && !self.check(TokenKind::Dot))
        {
            self.pos = saved_pos;
            self.errors.truncate(saved_errs);
            self.pending_gt = saved_gt;
            return Vec::new();
        }
        args
    }

    fn parse_param_list(&mut self) -> PResult<Vec<Param>> {
        let mut params = Vec::new();
        loop {
            let p_tok = self.expect(TokenKind::Ident, "Expected parameter name")?;
            self.expect(TokenKind::Colon, "Expected ':' after parameter name")?;
            let p_ty = self.parse_type()?;
            let def_val = if self.match_tok(TokenKind::Eq) {
                Some(self.parse_expr()?)
            } else {
                None
            };
            params.push(Param {
                loc: p_tok.loc,
                name: p_tok.lexeme,
                param_type: p_ty,
                default_value: def_val,
            });
            if !self.match_tok(TokenKind::Comma) {
                break;
            }
        }
        Ok(params)
    }

    fn parse_func_decl(&mut self, is_public: bool) -> PResult<FuncDecl> {
        let loc = self.expect(TokenKind::KwSeyal, "Expected 'seyal'")?.loc;
        let name = if self.match_tok(TokenKind::KwThodakkam) {
            "thodakkam".to_string()
        } else {
            self.expect(TokenKind::Ident, "Expected function name")?.lexeme
        };
        let (type_params, type_param_bounds) = self.parse_type_param_list()?;
        self.expect(TokenKind::LParen, "Expected '(' after function name")?;
        let params = if !self.check(TokenKind::RParen) {
            self.parse_param_list()?
        } else {
            Vec::new()
        };
        self.expect(TokenKind::RParen, "Expected ')' after parameters")?;
        let return_type = if self.match_tok(TokenKind::Colon) {
            Some(self.parse_type()?)
        } else {
            None
        };
        let body = if self.match_tok(TokenKind::FatArrow) {
            let expr_loc = self.peek().loc.clone();
            let ret_expr = self.parse_expr()?;
            self.expect(TokenKind::Semicolon, "Expected ';' after '=>' function body")?;
            BlockStmt {
                loc: expr_loc.clone(),
                statements: vec![Stmt::Return {
                    loc: expr_loc,
                    value: Some(ret_expr),
                }],
                tail_expr: None,
            }
        } else {
            self.parse_block()?
        };

        Ok(FuncDecl {
            loc,
            name,
            type_params,
            type_param_bounds,
            params,
            return_type,
            body,
            is_public,
            is_inline: false,
            is_noinline: false,
            is_export_c: false,
            is_naked: false,
            is_const: false,
            target_os_filter: String::new(),
            target_arch_filter: String::new(),
        })
    }

    fn parse_type_decl(&mut self, is_public: bool) -> PResult<Stmt> {
        let loc = self.expect(TokenKind::KwVagai, "Expected 'vagai'")?.loc;
        let name = self.expect(TokenKind::Ident, "Expected type name")?.lexeme;
        let (type_params, type_param_bounds) = self.parse_type_param_list()?;

        if self.match_tok(TokenKind::Eq) {
            let target_type = self.parse_type()?;
            self.expect(TokenKind::Semicolon, "Expected ';' after type alias")?;
            return Ok(Stmt::TypeAlias(TypeAliasDecl {
                loc,
                name,
                type_params,
                type_param_bounds,
                target_type,
                is_public,
                target_os_filter: String::new(),
                target_arch_filter: String::new(),
            }));
        }

        if self.match_tok(TokenKind::KwKattamaippu) {
            self.expect(TokenKind::LBrace, "Expected '{' in struct declaration")?;
            let fields = self.parse_field_list(true)?;
            self.expect(TokenKind::RBrace, "Expected '}' at end of struct")?;
            return Ok(Stmt::Struct(StructDecl {
                loc,
                name,
                type_params,
                type_param_bounds,
                fields,
                is_public,
                is_packed: false,
                alignment: 0,
                target_os_filter: String::new(),
                target_arch_filter: String::new(),
            }));
        }

        if self.match_tok(TokenKind::KwPattiyal) {
            self.expect(TokenKind::LBrace, "Expected '{' in enum declaration")?;
            let mut variants = Vec::new();
            while !self.check(TokenKind::RBrace) && !self.is_at_end() {
                let vtok = self.expect(TokenKind::Ident, "Expected enum variant name")?;
                let mut payload_type = None;
                let mut has_value = false;
                let mut explicit_value = 0i64;
                if self.match_tok(TokenKind::LParen) {
                    payload_type = Some(self.parse_type()?);
                    self.expect(TokenKind::RParen, "Expected ')' after variant payload type")?;
                } else if self.match_tok(TokenKind::Eq) {
                    let neg = self.match_tok(TokenKind::Minus);
                    let num = self.expect(TokenKind::IntLit, "Expected integer value for enum variant")?;
                    explicit_value = if neg { -(num.int_val as i64) } else { num.int_val as i64 };
                    has_value = true;
                }
                variants.push(EnumVariant {
                    loc: vtok.loc,
                    name: vtok.lexeme,
                    has_value,
                    explicit_value,
                    payload_type,
                });
                if !self.match_tok(TokenKind::Comma) {
                    break;
                }
            }
            self.expect(TokenKind::RBrace, "Expected '}' at end of enum")?;
            return Ok(Stmt::Enum(EnumDecl {
                loc,
                name,
                type_params,
                type_param_bounds,
                variants,
                is_public,
                target_os_filter: String::new(),
                target_arch_filter: String::new(),
            }));
        }

        if self.match_tok(TokenKind::KwOppu) {
            self.expect(TokenKind::LBrace, "Expected '{' in interface declaration")?;
            let mut methods = Vec::new();
            while !self.check(TokenKind::RBrace) && !self.is_at_end() {
                let m_loc = self.expect(TokenKind::KwSeyal, "Expected 'seyal' in interface method")?.loc;
                let m_name = self.expect(TokenKind::Ident, "Expected method name")?.lexeme;
                self.expect(TokenKind::LParen, "Expected '('")?;
                let params = if !self.check(TokenKind::RParen) {
                    self.parse_param_list()?
                } else {
                    Vec::new()
                };
                self.expect(TokenKind::RParen, "Expected ')'")?;
                let return_type = if self.match_tok(TokenKind::Colon) {
                    Some(self.parse_type()?)
                } else {
                    None
                };
                self.expect(TokenKind::Semicolon, "Expected ';' after interface method signature")?;
                methods.push(FuncDecl {
                    loc: m_loc.clone(),
                    name: m_name,
                    type_params: Vec::new(),
                    type_param_bounds: HashMap::new(),
                    params,
                    return_type,
                    body: BlockStmt {
                        loc: m_loc,
                        statements: Vec::new(),
                        tail_expr: None,
                    },
                    is_public: true,
                    is_inline: false,
                    is_noinline: false,
                    is_export_c: false,
                    is_naked: false,
                    is_const: false,
                    target_os_filter: String::new(),
                    target_arch_filter: String::new(),
                });
            }
            self.expect(TokenKind::RBrace, "Expected '}' at end of interface")?;
            return Ok(Stmt::Interface(InterfaceDecl {
                loc,
                name,
                methods,
                is_public,
                target_os_filter: String::new(),
                target_arch_filter: String::new(),
            }));
        }

        if self.match_tok(TokenKind::KwVaguppu) {
            let mut interfaces = Vec::new();
            if self.match_tok(TokenKind::Colon) {
                loop {
                    interfaces.push(self.expect(TokenKind::Ident, "Expected interface name")?.lexeme);
                    if !self.match_tok(TokenKind::Comma) {
                        break;
                    }
                }
            }
            self.expect(TokenKind::LBrace, "Expected '{' in class declaration")?;
            let mut fields = Vec::new();
            let mut constructors = Vec::new();
            let mut methods = Vec::new();
            let mut has_destructor = false;
            let mut destructor_loc = loc.clone();
            let mut destructor = None;
            let mut cur_public = true;

            while !self.check(TokenKind::RBrace) && !self.is_at_end() {
                if self.match_tok(TokenKind::KwPothu) {
                    if self.match_tok(TokenKind::Colon) {
                        cur_public = true;
                        continue;
                    }
                    // inline `pothu seyal ...`
                    if self.check(TokenKind::KwSeyal) {
                        methods.push(self.parse_func_decl(true)?);
                        continue;
                    }
                }
                if self.match_tok(TokenKind::KwThani) {
                    if self.match_tok(TokenKind::Colon) {
                        cur_public = false;
                        continue;
                    }
                    if self.check(TokenKind::KwSeyal) {
                        methods.push(self.parse_func_decl(false)?);
                        continue;
                    }
                }
                if self.match_tok(TokenKind::KwUruvakku) {
                    let c_loc = self.previous().loc.clone();
                    self.expect(TokenKind::LParen, "Expected '(' after 'uruvakku'")?;
                    let params = if !self.check(TokenKind::RParen) {
                        self.parse_param_list()?
                    } else {
                        Vec::new()
                    };
                    self.expect(TokenKind::RParen, "Expected ')' after constructor params")?;
                    let body = self.parse_block()?;
                    constructors.push(ConstructorDecl {
                        loc: c_loc,
                        params,
                        body,
                        is_public: cur_public,
                    });
                } else if self.match_tok(TokenKind::KwAzhi) {
                    destructor_loc = self.previous().loc.clone();
                    self.expect(TokenKind::LParen, "Expected '(' after 'azhi'")?;
                    self.expect(TokenKind::RParen, "Expected ')' after 'azhi('")?;
                    destructor = Some(self.parse_block()?);
                    has_destructor = true;
                } else if self.check(TokenKind::KwSeyal) {
                    methods.push(self.parse_func_decl(cur_public)?);
                } else {
                    let ftok = self.expect(TokenKind::Ident, "Expected field or method inside class")?;
                    self.expect(TokenKind::Colon, "Expected ':' after field name")?;
                    let fty = self.parse_type()?;
                    let fdef = if self.match_tok(TokenKind::Eq) {
                        Some(self.parse_expr()?)
                    } else {
                        None
                    };
                    self.expect(TokenKind::Semicolon, "Expected ';' after field")?;
                    fields.push(FieldDecl {
                        loc: ftok.loc,
                        name: ftok.lexeme,
                        field_type: fty,
                        default_value: fdef,
                        is_public: cur_public,
                    });
                }
            }
            self.expect(TokenKind::RBrace, "Expected '}' at end of class")?;
            return Ok(Stmt::Class(ClassDecl {
                loc,
                name,
                type_params,
                type_param_bounds,
                interfaces,
                fields,
                constructors,
                has_destructor,
                destructor_loc,
                destructor,
                methods,
                is_public,
                is_packed: false,
                alignment: 0,
                target_os_filter: String::new(),
                target_arch_filter: String::new(),
            }));
        }

        let err_loc = self.peek().loc.clone();
        self.report_error(err_loc, "Expected 'kattamaippu', 'pattiyal', 'vaguppu', 'oppu', or '=' after 'vagai'", "");
        Err(())
    }

    fn parse_field_list(&mut self, default_public: bool) -> PResult<Vec<FieldDecl>> {
        let mut fields = Vec::new();
        while !self.check(TokenKind::RBrace) && !self.is_at_end() {
            let mut is_pub = default_public;
            if self.match_tok(TokenKind::KwPothu) {
                is_pub = true;
            } else if self.match_tok(TokenKind::KwThani) {
                is_pub = false;
            }
            let ftok = self.expect(TokenKind::Ident, "Expected field name")?;
            self.expect(TokenKind::Colon, "Expected ':' after field name")?;
            let fty = self.parse_type()?;
            let def_val = if self.match_tok(TokenKind::Eq) {
                Some(self.parse_expr()?)
            } else {
                None
            };
            self.expect(TokenKind::Semicolon, "Expected ';' after field")?;
            fields.push(FieldDecl {
                loc: ftok.loc,
                name: ftok.lexeme,
                field_type: fty,
                default_value: def_val,
                is_public: is_pub,
            });
        }
        Ok(fields)
    }

    fn parse_ext_block_decl(&mut self, is_public: bool) -> PResult<ExtBlockDecl> {
        let loc = self.expect(TokenKind::KwVirivu, "Expected 'virivu'")?.loc;
        let target_name = self.expect(TokenKind::Ident, "Expected target struct/type name after 'virivu'")?.lexeme;
        self.expect(TokenKind::LBrace, "Expected '{' in 'virivu' block")?;
        let mut methods = Vec::new();
        while !self.check(TokenKind::RBrace) && !self.is_at_end() {
            let mut mpub = true;
            if self.match_tok(TokenKind::KwPothu) {
                mpub = true;
            } else if self.match_tok(TokenKind::KwThani) {
                mpub = false;
            }
            methods.push(self.parse_func_decl(mpub)?);
        }
        self.expect(TokenKind::RBrace, "Expected '}' at end of 'virivu' block")?;
        Ok(ExtBlockDecl {
            loc,
            target_name,
            methods,
            is_public,
            target_os_filter: String::new(),
            target_arch_filter: String::new(),
        })
    }

    fn parse_type(&mut self) -> PResult<TypeNode> {
        let loc = self.peek().loc.clone();
        if self.match_tok(TokenKind::Star) {
            return Ok(TypeNode::Pointer {
                loc,
                pointee: Box::new(self.parse_type()?),
            });
        }
        if self.match_tok(TokenKind::LParen) {
            let first = self.parse_type()?;
            if self.match_tok(TokenKind::Comma) {
                let mut elements = vec![first];
                if !self.check(TokenKind::RParen) {
                    loop {
                        elements.push(self.parse_type()?);
                        if !self.match_tok(TokenKind::Comma) {
                            break;
                        }
                    }
                }
                self.expect(TokenKind::RParen, "Expected ')' after tuple type")?;
                return Ok(TypeNode::Tuple { loc, elements });
            }
            self.expect(TokenKind::RParen, "Expected ')' after type")?;
            return Ok(first);
        }
        if self.match_tok(TokenKind::LBracket) {
            let elem = self.parse_type()?;
            if self.match_tok(TokenKind::Semicolon) {
                let sz_expr = self.parse_expr()?;
                let (size, size_expr) = match &sz_expr {
                    Expr::IntLit { value, .. } => (*value, None),
                    _ => (0, Some(Box::new(sz_expr))),
                };
                self.expect(TokenKind::RBracket, "Expected ']' at end of array type")?;
                return Ok(TypeNode::Array {
                    loc,
                    element_type: Box::new(elem),
                    size,
                    size_expr,
                });
            }
            self.expect(TokenKind::RBracket, "Expected ']' or '; N]' in array/slice type")?;
            return Ok(TypeNode::Slice {
                loc,
                element_type: Box::new(elem),
            });
        }
        if self.match_tok(TokenKind::KwSeyal) {
            self.expect(TokenKind::LParen, "Expected '(' after 'seyal' in function type")?;
            let mut param_types = Vec::new();
            if !self.check(TokenKind::RParen) {
                loop {
                    param_types.push(self.parse_type()?);
                    if !self.match_tok(TokenKind::Comma) {
                        break;
                    }
                }
            }
            self.expect(TokenKind::RParen, "Expected ')' after function type params")?;
            let return_type = if self.match_tok(TokenKind::Colon) {
                Some(Box::new(self.parse_type()?))
            } else {
                None
            };
            return Ok(TypeNode::Func {
                loc,
                param_types,
                return_type,
            });
        }
        if self.peek().kind.is_primitive_type() {
            let k = self.advance().kind;
            return Ok(TypeNode::Primitive { loc, kind: k });
        }
        if self.check(TokenKind::Ident) {
            let mut qualifier = String::new();
            let mut name = self.advance().lexeme.clone();
            if self.match_tok(TokenKind::Dot) {
                qualifier = name;
                name = self.expect(TokenKind::Ident, "Expected type name after '.'")?.lexeme;
            }
            let mut type_args = Vec::new();
            if self.match_tok(TokenKind::Lt) {
                loop {
                    type_args.push(self.parse_type()?);
                    if !self.match_tok(TokenKind::Comma) {
                        break;
                    }
                }
                self.expect_closing_angle("Expected '>' after generic type arguments")?;
            }
            return Ok(TypeNode::Named {
                loc,
                qualifier,
                name,
                type_args,
            });
        }

        self.report_error(loc, "Expected type name", "");
        Err(())
    }

    fn parse_block(&mut self) -> PResult<BlockStmt> {
        let loc = self.expect(TokenKind::LBrace, "Expected '{'")?.loc;
        let mut statements = Vec::new();
        let mut tail_expr = None;
        while !self.check(TokenKind::RBrace) && !self.is_at_end() {
            match self.parse_stmt_or_tail() {
                Ok(StmtOrTail::Stmt(s)) => statements.push(s),
                Ok(StmtOrTail::Tail(e)) => {
                    tail_expr = Some(Box::new(e));
                    break;
                }
                Err(_) => self.synchronize(),
            }
        }
        self.expect(TokenKind::RBrace, "Expected '}'")?;
        Ok(BlockStmt {
            loc,
            statements,
            tail_expr,
        })
    }

    fn parse_stmt(&mut self) -> PResult<Stmt> {
        match self.parse_stmt_or_tail()? {
            StmtOrTail::Stmt(s) => Ok(s),
            StmtOrTail::Tail(e) => {
                let loc = self.peek().loc.clone();
                self.report_error(loc, "Expected ';' after expression statement", "");
                Ok(Stmt::Expr(e.loc().clone(), e))
            }
        }
    }

    fn parse_stmt_or_tail(&mut self) -> PResult<StmtOrTail> {
        if self.check(TokenKind::KwEdu) {
            return Ok(StmtOrTail::Stmt(self.parse_let_else_or_var_decl()?));
        }
        if self.check(TokenKind::KwMaradha) {
            return Ok(StmtOrTail::Stmt(Stmt::VarDecl(self.parse_var_decl(true)?)));
        }
        if self.check(TokenKind::At) && self.peek_n(1).kind == TokenKind::Ident && self.peek_n(2).kind == TokenKind::Colon {
            return Ok(StmtOrTail::Stmt(self.parse_labeled_loop()?));
        }
        if self.check(TokenKind::At) {
            return Ok(StmtOrTail::Stmt(self.parse_cond_start_stmt()?));
        }
        if self.check(TokenKind::KwSei) {
            return Ok(StmtOrTail::Stmt(self.parse_do_while_stmt()?));
        }
        if self.check(TokenKind::KwOvvoru) {
            return Ok(StmtOrTail::Stmt(self.parse_for_stmt()?));
        }
        if self.check(TokenKind::KwOvvondraga) {
            return Ok(StmtOrTail::Stmt(self.parse_foreach_stmt()?));
        }
        if self.check(TokenKind::KwPoruthu) {
            return Ok(StmtOrTail::Stmt(Stmt::Match(self.parse_match_stmt()?)));
        }
        if self.check(TokenKind::KwMudivil) {
            return Ok(StmtOrTail::Stmt(self.parse_defer_stmt()?));
        }
        if self.check(TokenKind::KwThiruppu) {
            return Ok(StmtOrTail::Stmt(self.parse_return_stmt()?));
        }
        if self.match_tok(TokenKind::KwNiruthu) {
            let loc = self.previous().loc.clone();
            let label = if self.match_tok(TokenKind::At) {
                self.expect(TokenKind::Ident, "Expected loop label name after '@'")?.lexeme
            } else {
                String::new()
            };
            self.expect(TokenKind::Semicolon, "Expected ';' after 'niruthu'")?;
            return Ok(StmtOrTail::Stmt(Stmt::Break { loc, label }));
        }
        if self.match_tok(TokenKind::KwThodaru) {
            let loc = self.previous().loc.clone();
            let label = if self.match_tok(TokenKind::At) {
                self.expect(TokenKind::Ident, "Expected loop label name after '@'")?.lexeme
            } else {
                String::new()
            };
            self.expect(TokenKind::Semicolon, "Expected ';' after 'thodaru'")?;
            return Ok(StmtOrTail::Stmt(Stmt::Continue { loc, label }));
        }
        if self.check(TokenKind::LBrace) {
            return Ok(StmtOrTail::Stmt(Stmt::Block(self.parse_block()?)));
        }
        self.parse_assign_or_expr_stmt()
    }

    fn parse_labeled_loop(&mut self) -> PResult<Stmt> {
        let loc = self.peek().loc.clone();
        self.advance(); // '@'
        let label = self.advance().lexeme.clone();
        self.expect(TokenKind::Colon, "Expected ':' after loop label")?;
        if self.check(TokenKind::At) {
            let w_loc = self.peek().loc.clone();
            let (cond, let_pat) = self.parse_cond_marker()?;
            self.expect(TokenKind::KwVarai, "Expected 'varai' loop after label")?;
            let body = self.parse_block()?;
            Ok(Stmt::While {
                loc: w_loc,
                label,
                condition: cond,
                let_pattern: let_pat,
                body,
            })
        } else if self.check(TokenKind::KwSei) {
            match self.parse_do_while_stmt()? {
                Stmt::DoWhile { loc, body, condition, .. } => Ok(Stmt::DoWhile {
                    loc,
                    label,
                    body,
                    condition,
                }),
                _ => unreachable!(),
            }
        } else if self.check(TokenKind::KwOvvoru) {
            match self.parse_for_stmt()? {
                Stmt::For {
                    loc,
                    init,
                    condition,
                    step,
                    body,
                    ..
                } => Ok(Stmt::For {
                    loc,
                    label,
                    init,
                    condition,
                    step,
                    body,
                }),
                _ => unreachable!(),
            }
        } else if self.check(TokenKind::KwOvvondraga) {
            match self.parse_foreach_stmt()? {
                Stmt::Foreach {
                    loc,
                    var_name,
                    var_names,
                    var_locs,
                    collection,
                    range_end,
                    range_inclusive,
                    body,
                    ..
                } => Ok(Stmt::Foreach {
                    loc,
                    label,
                    var_name,
                    var_names,
                    var_locs,
                    collection,
                    range_end,
                    range_inclusive,
                    body,
                }),
                _ => unreachable!(),
            }
        } else {
            self.report_error(loc, format!("Labeled '@{}:' must precede a loop", label), "");
            Err(())
        }
    }

    fn parse_let_else_or_var_decl(&mut self) -> PResult<Stmt> {
        let loc = self.peek().loc.clone();
        if self.peek_n(1).kind == TokenKind::KwMaari
            || (self.peek_n(1).kind == TokenKind::Ident && self.peek_n(2).kind == TokenKind::Colon)
        {
            return Ok(Stmt::VarDecl(self.parse_var_decl(false)?));
        }
        if self.peek_n(1).kind == TokenKind::Ident
            && matches!(self.peek_n(2).kind, TokenKind::ColonEq | TokenKind::Eq)
        {
            self.advance(); // 'edu'
            let name_tok = self.advance().clone();
            self.advance(); // ':=' or '='
            let init_expr = self.parse_expr()?;
            if self.match_tok(TokenKind::KwIllayanil) {
                let else_blk = self.parse_block()?;
                self.match_tok(TokenKind::Semicolon);
                return Ok(Stmt::LetElse {
                    loc,
                    pattern: Expr::Ident {
                        loc: name_tok.loc,
                        name: name_tok.lexeme,
                        type_args: Vec::new(),
                    },
                    scrutinee: init_expr,
                    else_block: Some(else_blk),
                });
            }
            self.expect(TokenKind::Semicolon, "Expected ';' after variable declaration")?;
            return Ok(Stmt::VarDecl(VarDeclStmt {
                loc,
                is_const: false,
                is_mutable: false,
                is_public: false,
                name: name_tok.lexeme,
                type_annotation: None,
                initializer: init_expr,
                target_os_filter: String::new(),
                target_arch_filter: String::new(),
            }));
        }

        let starts_composite =
            matches!(self.peek_n(1).kind, TokenKind::LBrace | TokenKind::LParen);
        if starts_composite {
            let saved_pos = self.pos;
            let saved_errs = self.errors.len();
            if let Ok(dest) = self.parse_destructure_decl() {
                return Ok(dest);
            }
            self.pos = saved_pos;
            self.errors.truncate(saved_errs);
        }

        let saved_pos = self.pos;
        let saved_errs = self.errors.len();
        let prev_pat = self.in_pattern_context;
        self.advance(); // 'edu'
        self.in_pattern_context = true;
        let pat_res = self.parse_expr();
        self.in_pattern_context = prev_pat;
        if let Ok(pat) = pat_res {
            if self.match_tok(TokenKind::ColonEq) || self.match_tok(TokenKind::Eq) {
                if let Ok(scrut) = self.parse_expr() {
                    if self.match_tok(TokenKind::KwIllayanil) {
                        if let Ok(else_blk) = self.parse_block() {
                            self.match_tok(TokenKind::Semicolon);
                            return Ok(Stmt::LetElse {
                                loc,
                                pattern: pat,
                                scrutinee: scrut,
                                else_block: Some(else_blk),
                            });
                        }
                    } else if matches!(pat, Expr::TupleLit { .. } | Expr::StructLit { .. })
                        && self.match_tok(TokenKind::Semicolon)
                    {
                        return Ok(Stmt::LetElse {
                            loc,
                            pattern: pat,
                            scrutinee: scrut,
                            else_block: None,
                        });
                    }
                }
            }
        }
        self.pos = saved_pos;
        self.errors.truncate(saved_errs);

        if starts_composite {
            self.parse_destructure_decl()
        } else {
            Ok(Stmt::VarDecl(self.parse_var_decl(false)?))
        }
    }

    fn parse_destructure_decl(&mut self) -> PResult<Stmt> {
        let loc = self.expect(TokenKind::KwEdu, "Expected 'edu'")?.loc;
        let mut is_tuple = false;
        let mut bindings = Vec::new();
        if self.match_tok(TokenKind::LParen) {
            is_tuple = true;
            let mut idx = 0usize;
            while !self.check(TokenKind::RParen) && !self.is_at_end() {
                let is_mut = self.match_tok(TokenKind::KwMaari);
                let vtok = self.expect(TokenKind::Ident, "Expected variable name in tuple destructuring")?;
                bindings.push(DestructureBinding {
                    loc: vtok.loc,
                    field_name: idx.to_string(),
                    local_name: vtok.lexeme,
                    is_mutable: is_mut,
                });
                idx += 1;
                if !self.match_tok(TokenKind::Comma) {
                    break;
                }
            }
            self.expect(TokenKind::RParen, "Expected ')' at end of tuple destructuring")?;
        } else {
            self.expect(TokenKind::LBrace, "Expected '{' or '(' in destructuring binding")?;
            while !self.check(TokenKind::RBrace) && !self.is_at_end() {
                let is_mut = self.match_tok(TokenKind::KwMaari);
                let ftok = self.expect(TokenKind::Ident, "Expected field name in struct destructuring")?;
                let local_name = if self.match_tok(TokenKind::Colon) {
                    self.expect(TokenKind::Ident, "Expected local name after ':'")?.lexeme
                } else {
                    ftok.lexeme.clone()
                };
                bindings.push(DestructureBinding {
                    loc: ftok.loc,
                    field_name: ftok.lexeme,
                    local_name,
                    is_mutable: is_mut,
                });
                if !self.match_tok(TokenKind::Comma) {
                    break;
                }
            }
            self.expect(TokenKind::RBrace, "Expected '}' at end of struct destructuring")?;
        }
        if !self.match_tok(TokenKind::ColonEq) && !self.match_tok(TokenKind::Eq) {
            let l = self.peek().loc.clone();
            self.report_error(l, "Expected ':=' or '=' after destructuring pattern", "");
            return Err(());
        }
        let initializer = self.parse_expr()?;
        self.expect(TokenKind::Semicolon, "Expected ';' after destructuring declaration")?;
        Ok(Stmt::DestructureDecl {
            loc,
            is_tuple,
            bindings,
            initializer,
        })
    }

    fn parse_var_decl(&mut self, is_const: bool) -> PResult<VarDeclStmt> {
        let loc = self.peek().loc.clone();
        self.advance(); // 'edu' or 'maradha'
        let mut is_mutable = false;
        if !is_const && self.match_tok(TokenKind::KwMaari) {
            is_mutable = true;
        }
        let name_tok = self.expect(TokenKind::Ident, "Expected variable name")?;
        let mut type_annotation = None;
        let initializer = if self.match_tok(TokenKind::ColonEq) {
            self.parse_expr()?
        } else if self.match_tok(TokenKind::Colon) {
            type_annotation = Some(self.parse_type()?);
            self.expect(TokenKind::Eq, "Expected '=' after type annotation in declaration")?;
            self.parse_expr()?
        } else {
            let l = self.peek().loc.clone();
            self.report_error(l, "Expected ':=' or ': Type =' in declaration", "");
            return Err(());
        };
        self.expect(TokenKind::Semicolon, "Expected ';' after variable declaration")?;
        Ok(VarDeclStmt {
            loc,
            is_const,
            is_mutable,
            is_public: false,
            name: name_tok.lexeme,
            type_annotation,
            initializer,
            target_os_filter: String::new(),
            target_arch_filter: String::new(),
        })
    }

    fn parse_cond_marker(&mut self) -> PResult<(Expr, Option<Expr>)> {
        self.expect(TokenKind::At, "Expected '@'")?;
        self.expect(TokenKind::LParen, "Expected '(' after '@'")?;
        if self.match_tok(TokenKind::KwEdu) {
            let prev_pat = self.in_pattern_context;
            self.in_pattern_context = true;
            let pat = self.parse_expr();
            self.in_pattern_context = prev_pat;
            let pat = pat?;
            if !self.match_tok(TokenKind::ColonEq) && !self.match_tok(TokenKind::Eq) {
                let l = self.peek().loc.clone();
                self.report_error(l, "Expected ':=' after pattern in '@(edu ...)'", "");
                return Err(());
            }
            let scrut = self.parse_expr()?;
            self.expect(TokenKind::RParen, "Expected ')' after condition")?;
            return Ok((scrut, Some(pat)));
        }
        let cond = self.parse_expr()?;
        self.expect(TokenKind::RParen, "Expected ')' after condition")?;
        Ok((cond, None))
    }

    fn parse_cond_start_stmt(&mut self) -> PResult<Stmt> {
        let loc = self.peek().loc.clone();
        let (cond, let_pat) = self.parse_cond_marker()?;
        if self.match_tok(TokenKind::KwEnil) {
            Ok(Stmt::If(self.parse_if_stmt(cond, loc, let_pat)?))
        } else if self.match_tok(TokenKind::KwVarai) {
            let body = self.parse_block()?;
            Ok(Stmt::While {
                loc,
                label: String::new(),
                condition: cond,
                let_pattern: let_pat,
                body,
            })
        } else {
            let l = self.peek().loc.clone();
            self.report_error(l, "Expected 'enil' or 'varai' after '@(...)' condition", "");
            Err(())
        }
    }

    fn parse_if_stmt(&mut self, first_cond: Expr, loc: SourceLocation, first_let_pat: Option<Expr>) -> PResult<IfStmt> {
        let body = self.parse_block()?;
        let if_branch = IfBranch {
            loc: loc.clone(),
            condition: first_cond,
            body,
            let_pattern: first_let_pat,
        };
        let mut else_if_branches = Vec::new();
        while self.check(TokenKind::At) && self.peek_n(1).kind == TokenKind::LParen {
            let saved_pos = self.pos;
            let saved_errs = self.errors.len();
            let br_loc = self.peek().loc.clone();
            if let Ok((br_cond, br_let)) = self.parse_cond_marker() {
                if self.match_tok(TokenKind::KwAllathu) {
                    self.expect(TokenKind::KwEnil, "Expected 'enil' after 'allathu'")?;
                    let br_body = self.parse_block()?;
                    else_if_branches.push(IfBranch {
                        loc: br_loc,
                        condition: br_cond,
                        body: br_body,
                        let_pattern: br_let,
                    });
                    continue;
                }
            }
            self.pos = saved_pos;
            self.errors.truncate(saved_errs);
            break;
        }
        let else_branch = if self.match_tok(TokenKind::KwIllayanil) {
            Some(self.parse_block()?)
        } else {
            None
        };
        Ok(IfStmt {
            loc,
            if_branch,
            else_if_branches,
            else_branch,
        })
    }

    fn parse_do_while_stmt(&mut self) -> PResult<Stmt> {
        let loc = self.expect(TokenKind::KwSei, "Expected 'sei'")?.loc;
        let body = self.parse_block()?;
        let mut has_leading_varai = false;
        let cond = if self.check(TokenKind::At) {
            let (c, _) = self.parse_cond_marker()?;
            c
        } else {
            self.expect(TokenKind::KwVarai, "Expected 'varai' after 'sei' block")?;
            has_leading_varai = true;
            if self.check(TokenKind::At) {
                let (c, _) = self.parse_cond_marker()?;
                c
            } else {
                self.expect(TokenKind::LParen, "Expected '(' for 'sei ... varai' condition")?;
                let c = self.parse_expr()?;
                self.expect(TokenKind::RParen, "Expected ')'")?;
                c
            }
        };
        if !has_leading_varai {
            self.expect(TokenKind::KwVarai, "Expected 'varai' after 'sei ... @(cond)'")?;
        }
        self.match_tok(TokenKind::Semicolon);
        Ok(Stmt::DoWhile {
            loc,
            label: String::new(),
            body,
            condition: cond,
        })
    }

    fn parse_for_stmt(&mut self) -> PResult<Stmt> {
        let loc = self.expect(TokenKind::KwOvvoru, "Expected 'ovvoru'")?.loc;
        if self.match_tok(TokenKind::LParen) {
            let init = if self.match_tok(TokenKind::Semicolon) {
                None
            } else {
                Some(Box::new(self.parse_stmt()?))
            };
            let condition = if !self.check(TokenKind::Semicolon) {
                Some(self.parse_expr()?)
            } else {
                None
            };
            self.expect(TokenKind::Semicolon, "Expected ';' after 'ovvoru' condition")?;
            let step = if !self.check(TokenKind::RParen) {
                let s = match self.parse_assign_or_expr_no_semi()? {
                    s => s,
                };
                Some(Box::new(s))
            } else {
                None
            };
            self.expect(TokenKind::RParen, "Expected ')' after 'ovvoru' header")?;
            let body = self.parse_block()?;
            return Ok(Stmt::For {
                loc,
                label: String::new(),
                init,
                condition,
                step,
                body,
            });
        }

        // `ovvoru x ul expr { ... }` form
        self.parse_foreach_body(loc)
    }

    fn parse_foreach_stmt(&mut self) -> PResult<Stmt> {
        let loc = self.expect(TokenKind::KwOvvondraga, "Expected 'ovvondraga'")?.loc;
        self.parse_foreach_body(loc)
    }

    fn parse_foreach_body(&mut self, loc: SourceLocation) -> PResult<Stmt> {
        let mut var_names = Vec::new();
        let mut var_locs = Vec::new();
        if self.match_tok(TokenKind::LParen) {
            loop {
                let t = self.expect(TokenKind::Ident, "Expected loop variable name")?;
                var_names.push(t.lexeme);
                var_locs.push(t.loc);
                if !self.match_tok(TokenKind::Comma) {
                    break;
                }
            }
            self.expect(TokenKind::RParen, "Expected ')' after loop variables")?;
        } else {
            let t = self.expect(TokenKind::Ident, "Expected loop variable name")?;
            var_names.push(t.lexeme);
            var_locs.push(t.loc);
        }
        let var_name = var_names[0].clone();
        self.expect(TokenKind::KwUl, "Expected 'ul' after loop variable")?;
        let prev_sup = self.suppress_struct_lit;
        self.suppress_struct_lit = true;
        let collection = self.parse_expr()?;
        let mut range_end = None;
        let mut range_inclusive = false;
        if self.match_tok(TokenKind::DotDot) {
            if self.match_tok(TokenKind::Eq) {
                range_inclusive = true;
            }
            range_end = Some(self.parse_expr()?);
        }
        self.suppress_struct_lit = prev_sup;
        let body = self.parse_block()?;
        Ok(Stmt::Foreach {
            loc,
            label: String::new(),
            var_name,
            var_names,
            var_locs,
            collection,
            range_end,
            range_inclusive,
            body,
        })
    }

    fn parse_match_stmt(&mut self) -> PResult<MatchStmt> {
        let loc = self.expect(TokenKind::KwPoruthu, "Expected 'poruthu'")?.loc;
        let prev_sup = self.suppress_struct_lit;
        self.suppress_struct_lit = true;
        let scrutinee = self.parse_expr()?;
        self.suppress_struct_lit = prev_sup;
        self.expect(TokenKind::LBrace, "Expected '{' after 'poruthu' expression")?;

        let mut arms = Vec::new();
        let mut default_arm = None;
        while !self.check(TokenKind::RBrace) && !self.is_at_end() {
            if self.match_tok(TokenKind::KwNilai) {
                let arm_loc = self.previous().loc.clone();
                let prev_s = self.suppress_struct_lit;
                let prev_p = self.in_pattern_context;
                self.suppress_struct_lit = true;
                self.in_pattern_context = true;
                let pattern = self.parse_expr()?;
                let mut range_end = None;
                let mut range_inclusive = false;
                let mut extra_patterns = Vec::new();
                if self.match_tok(TokenKind::DotDot) {
                    if self.match_tok(TokenKind::Eq) {
                        range_inclusive = true;
                    }
                    range_end = Some(self.parse_expr()?);
                } else {
                    while self.match_tok(TokenKind::Pipe) {
                        extra_patterns.push(self.parse_expr()?);
                    }
                }
                self.suppress_struct_lit = prev_s;
                self.in_pattern_context = prev_p;
                let guard = if self.check(TokenKind::At) {
                    Some(self.parse_cond_marker()?.0)
                } else {
                    None
                };
                let body = self.parse_match_arm_body()?;
                arms.push(MatchArm {
                    loc: arm_loc,
                    pattern,
                    extra_patterns,
                    range_end,
                    range_inclusive,
                    binding_name: String::new(),
                    guard,
                    body,
                });
            } else if self.match_tok(TokenKind::KwMatravai) {
                default_arm = Some(self.parse_match_arm_body()?);
            } else {
                let l = self.peek().loc.clone();
                self.report_error(l, "Expected 'nilai' or 'matravai' inside 'poruthu'", "");
                return Err(());
            }
        }
        self.expect(TokenKind::RBrace, "Expected '}' at end of 'poruthu'")?;
        Ok(MatchStmt {
            loc,
            scrutinee,
            arms,
            default_arm,
        })
    }

    fn parse_match_arm_body(&mut self) -> PResult<BlockStmt> {
        if self.match_tok(TokenKind::FatArrow) {
            let a_loc = self.previous().loc.clone();
            let expr = self.parse_expr()?;
            let _ = self.match_tok(TokenKind::Comma) || self.match_tok(TokenKind::Semicolon);
            return Ok(BlockStmt {
                loc: a_loc,
                statements: Vec::new(),
                tail_expr: Some(Box::new(expr)),
            });
        }
        let b = self.parse_block()?;
        self.match_tok(TokenKind::Comma);
        Ok(b)
    }

    fn parse_return_stmt(&mut self) -> PResult<Stmt> {
        let loc = self.expect(TokenKind::KwThiruppu, "Expected 'thiruppu'")?.loc;
        let value = if !self.check(TokenKind::Semicolon) {
            Some(self.parse_expr()?)
        } else {
            None
        };
        self.expect(TokenKind::Semicolon, "Expected ';' after 'thiruppu'")?;
        Ok(Stmt::Return { loc, value })
    }

    fn parse_defer_stmt(&mut self) -> PResult<Stmt> {
        let loc = self.expect(TokenKind::KwMudivil, "Expected 'mudivil'")?.loc;
        let on_error_only = self.match_tok(TokenKind::Question);
        let action = if self.check(TokenKind::LBrace) {
            Stmt::Block(self.parse_block()?)
        } else {
            self.parse_stmt()?
        };
        Ok(Stmt::Defer {
            loc,
            action: Box::new(action),
            on_error_only,
        })
    }

    fn parse_assign_or_expr_no_semi(&mut self) -> PResult<Stmt> {
        let expr = self.parse_expr()?;
        let op_opt = match self.peek().kind {
            TokenKind::Eq => Some(TokenKind::Eq),
            TokenKind::PlusEq => Some(TokenKind::PlusEq),
            TokenKind::MinusEq => Some(TokenKind::MinusEq),
            TokenKind::StarEq => Some(TokenKind::StarEq),
            TokenKind::SlashEq => Some(TokenKind::SlashEq),
            TokenKind::PercentEq => Some(TokenKind::PercentEq),
            _ => None,
        };
        if let Some(op) = op_opt {
            let loc = self.advance().loc.clone();
            let value = self.parse_expr()?;
            Ok(Stmt::Assign {
                loc,
                target: expr,
                value,
                op,
            })
        } else {
            Ok(Stmt::Expr(expr.loc().clone(), expr))
        }
    }

    fn parse_assign_or_expr_stmt(&mut self) -> PResult<StmtOrTail> {
        let expr = self.parse_expr()?;
        let op_opt = match self.peek().kind {
            TokenKind::Eq => Some(TokenKind::Eq),
            TokenKind::PlusEq => Some(TokenKind::PlusEq),
            TokenKind::MinusEq => Some(TokenKind::MinusEq),
            TokenKind::StarEq => Some(TokenKind::StarEq),
            TokenKind::SlashEq => Some(TokenKind::SlashEq),
            TokenKind::PercentEq => Some(TokenKind::PercentEq),
            _ => None,
        };
        if let Some(op) = op_opt {
            let loc = self.advance().loc.clone();
            let value = self.parse_expr()?;
            self.expect(TokenKind::Semicolon, "Expected ';' after assignment")?;
            return Ok(StmtOrTail::Stmt(Stmt::Assign {
                loc,
                target: expr,
                value,
                op,
            }));
        }
        if self.check(TokenKind::RBrace) {
            return Ok(StmtOrTail::Tail(expr));
        }
        self.expect(TokenKind::Semicolon, "Expected ';' after expression")?;
        Ok(StmtOrTail::Stmt(Stmt::Expr(expr.loc().clone(), expr)))
    }

    fn can_start_expr_token(k: TokenKind) -> bool {
        matches!(
            k,
            TokenKind::IntLit
                | TokenKind::FloatLit
                | TokenKind::CharLit
                | TokenKind::StringLit
                | TokenKind::InterpStart
                | TokenKind::KwAam
                | TokenKind::KwIllai
                | TokenKind::KwVerumai
                | TokenKind::KwSuya
                | TokenKind::KwSorgal
                | TokenKind::KwV4f32
                | TokenKind::KwV4f64
                | TokenKind::KwV4i32
                | TokenKind::Ident
                | TokenKind::KwAlavuOf
                | TokenKind::LParen
                | TokenKind::LBracket
                | TokenKind::KwSeyal
                | TokenKind::LBrace
                | TokenKind::At
                | TokenKind::KwPoruthu
                | TokenKind::Bang
                | TokenKind::Minus
                | TokenKind::Tilde
                | TokenKind::Amp
                | TokenKind::Star
        )
    }

    fn has_ternary_colon_ahead(&self) -> bool {
        if !Self::can_start_expr_token(self.peek_n(1).kind) {
            return false;
        }
        let mut brace_depth = 0usize;
        let needed_colons = self.ternary_then_depth + 1;
        let mut found_colons = 0usize;
        let mut i = 1usize;
        loop {
            match self.peek_n(i).kind {
                TokenKind::EndOfFile => return false,
                TokenKind::LParen | TokenKind::LBracket | TokenKind::LBrace => brace_depth += 1,
                TokenKind::RParen | TokenKind::RBracket | TokenKind::RBrace => {
                    if brace_depth == 0 {
                        return false;
                    }
                    brace_depth -= 1;
                }
                TokenKind::Semicolon
                | TokenKind::Comma
                | TokenKind::Eq
                | TokenKind::ColonEq
                | TokenKind::FatArrow => {
                    if brace_depth == 0 {
                        return false;
                    }
                }
                TokenKind::Colon => {
                    if brace_depth == 0 {
                        found_colons += 1;
                        if found_colons >= needed_colons {
                            return true;
                        }
                    }
                }
                _ => {}
            }
            i += 1;
        }
    }

    fn is_struct_lit_ahead(&self) -> bool {
        if self.in_pattern_context && self.check(TokenKind::LBrace) {
            let k1 = self.peek_n(1).kind;
            let k2 = self.peek_n(2).kind;
            if k1 == TokenKind::Ident && (k2 == TokenKind::Colon || k2 == TokenKind::Comma) {
                return true;
            }
            if k1 == TokenKind::Ident && k2 == TokenKind::RBrace {
                return matches!(
                    self.peek_n(3).kind,
                    TokenKind::LBrace
                        | TokenKind::FatArrow
                        | TokenKind::Colon
                        | TokenKind::At
                        | TokenKind::ColonEq
                        | TokenKind::Eq
                        | TokenKind::KwIllayanil
                        | TokenKind::Comma
                );
            }
            return false;
        }
        if self.suppress_struct_lit {
            return false;
        }
        self.check(TokenKind::LBrace)
            && (self.peek_n(1).kind == TokenKind::RBrace
                || (self.peek_n(1).kind == TokenKind::Ident
                    && matches!(
                        self.peek_n(2).kind,
                        TokenKind::Colon | TokenKind::Comma | TokenKind::RBrace
                    )))
    }

    fn parse_struct_lit_fields(&mut self) -> PResult<Vec<FieldInit>> {
        self.advance(); // '{'
        let mut fields = Vec::new();
        while !self.check(TokenKind::RBrace) && !self.is_at_end() {
            let fname = self.expect(TokenKind::Ident, "Expected field name in struct literal")?;
            let val = if self.match_tok(TokenKind::Colon) {
                self.parse_expr()?
            } else {
                Expr::Ident {
                    loc: fname.loc.clone(),
                    name: fname.lexeme.clone(),
                    type_args: Vec::new(),
                }
            };
            fields.push(FieldInit {
                loc: fname.loc,
                name: fname.lexeme,
                value: val,
            });
            if !self.match_tok(TokenKind::Comma) {
                break;
            }
        }
        self.expect(TokenKind::RBrace, "Expected '}' at end of struct literal")?;
        Ok(fields)
    }

    pub fn parse_expr(&mut self) -> PResult<Expr> {
        self.parse_pipeline()
    }

    fn parse_pipeline(&mut self) -> PResult<Expr> {
        let mut expr = self.parse_ternary()?;
        while self.match_tok(TokenKind::PipeGt) {
            let pipe_loc = self.previous().loc.clone();
            let rhs = self.parse_ternary()?;
            match rhs {
                Expr::Call {
                    loc,
                    callee,
                    mut args,
                    mut arg_names,
                } => {
                    args.insert(0, expr);
                    if !arg_names.is_empty() {
                        arg_names.insert(0, String::new());
                    }
                    expr = Expr::Call {
                        loc,
                        callee,
                        args,
                        arg_names,
                    };
                }
                Expr::Ident { .. } | Expr::Member { .. } => {
                    expr = Expr::Call {
                        loc: pipe_loc,
                        callee: Box::new(rhs),
                        args: vec![expr],
                        arg_names: Vec::new(),
                    };
                }
                _ => {
                    self.report_error(pipe_loc, "Expected function name or call after '|>'", "");
                    return Err(());
                }
            }
        }
        Ok(expr)
    }

    fn parse_ternary(&mut self) -> PResult<Expr> {
        let cond = self.parse_coalesce()?;
        if self.match_tok(TokenKind::Question) {
            let loc = self.previous().loc.clone();
            self.ternary_then_depth += 1;
            let then_res = self.parse_expr();
            self.ternary_then_depth -= 1;
            let then_expr = then_res?;
            self.expect(TokenKind::Colon, "Expected ':' in ternary expression")?;
            let else_expr = self.parse_ternary()?;
            return Ok(Expr::Ternary {
                loc,
                cond: Box::new(cond),
                then_expr: Box::new(then_expr),
                else_expr: Box::new(else_expr),
            });
        }
        Ok(cond)
    }

    fn parse_coalesce(&mut self) -> PResult<Expr> {
        let mut expr = self.parse_cast()?;
        while self.match_tok(TokenKind::QuestionQuestion) {
            let loc = self.previous().loc.clone();
            let rhs = self.parse_cast()?;
            expr = Expr::Binary {
                loc,
                op: TokenKind::QuestionQuestion,
                lhs: Box::new(expr),
                rhs: Box::new(rhs),
            };
        }
        Ok(expr)
    }

    fn parse_cast(&mut self) -> PResult<Expr> {
        let mut expr = self.parse_logical_or()?;
        while self.match_tok(TokenKind::KwAaga) {
            let loc = self.previous().loc.clone();
            let target_type = self.parse_type()?;
            expr = Expr::Cast {
                loc,
                expr: Box::new(expr),
                target_type,
            };
        }
        Ok(expr)
    }

    fn parse_logical_or(&mut self) -> PResult<Expr> {
        let mut expr = self.parse_logical_and()?;
        while self.match_tok(TokenKind::PipePipe) {
            let loc = self.previous().loc.clone();
            let rhs = self.parse_logical_and()?;
            expr = Expr::Binary {
                loc,
                op: TokenKind::PipePipe,
                lhs: Box::new(expr),
                rhs: Box::new(rhs),
            };
        }
        Ok(expr)
    }

    fn parse_logical_and(&mut self) -> PResult<Expr> {
        let mut expr = self.parse_bit_or()?;
        while self.match_tok(TokenKind::AmpAmp) {
            let loc = self.previous().loc.clone();
            let rhs = self.parse_bit_or()?;
            expr = Expr::Binary {
                loc,
                op: TokenKind::AmpAmp,
                lhs: Box::new(expr),
                rhs: Box::new(rhs),
            };
        }
        Ok(expr)
    }

    fn parse_bit_or(&mut self) -> PResult<Expr> {
        let mut expr = self.parse_bit_xor()?;
        while !self.in_pattern_context && self.match_tok(TokenKind::Pipe) {
            let loc = self.previous().loc.clone();
            let rhs = self.parse_bit_xor()?;
            expr = Expr::Binary {
                loc,
                op: TokenKind::Pipe,
                lhs: Box::new(expr),
                rhs: Box::new(rhs),
            };
        }
        Ok(expr)
    }

    fn parse_bit_xor(&mut self) -> PResult<Expr> {
        let mut expr = self.parse_bit_and()?;
        while self.match_tok(TokenKind::Caret) {
            let loc = self.previous().loc.clone();
            let rhs = self.parse_bit_and()?;
            expr = Expr::Binary {
                loc,
                op: TokenKind::Caret,
                lhs: Box::new(expr),
                rhs: Box::new(rhs),
            };
        }
        Ok(expr)
    }

    fn parse_bit_and(&mut self) -> PResult<Expr> {
        let mut expr = self.parse_equality()?;
        while self.match_tok(TokenKind::Amp) {
            let loc = self.previous().loc.clone();
            let rhs = self.parse_equality()?;
            expr = Expr::Binary {
                loc,
                op: TokenKind::Amp,
                lhs: Box::new(expr),
                rhs: Box::new(rhs),
            };
        }
        Ok(expr)
    }

    fn parse_equality(&mut self) -> PResult<Expr> {
        let mut expr = self.parse_relational()?;
        while matches!(self.peek().kind, TokenKind::EqEq | TokenKind::BangEq) {
            let op = self.advance().kind;
            let loc = self.previous().loc.clone();
            let rhs = self.parse_relational()?;
            expr = Expr::Binary {
                loc,
                op,
                lhs: Box::new(expr),
                rhs: Box::new(rhs),
            };
        }
        Ok(expr)
    }

    fn parse_relational(&mut self) -> PResult<Expr> {
        let mut expr = self.parse_shift()?;
        while matches!(
            self.peek().kind,
            TokenKind::Lt | TokenKind::LtEq | TokenKind::Gt | TokenKind::GtEq
        ) {
            let op = self.advance().kind;
            let loc = self.previous().loc.clone();
            let rhs = self.parse_shift()?;
            expr = Expr::Binary {
                loc,
                op,
                lhs: Box::new(expr),
                rhs: Box::new(rhs),
            };
        }
        Ok(expr)
    }

    fn parse_shift(&mut self) -> PResult<Expr> {
        let mut expr = self.parse_additive()?;
        while matches!(self.peek().kind, TokenKind::Shl | TokenKind::Shr) {
            let op = self.advance().kind;
            let loc = self.previous().loc.clone();
            let rhs = self.parse_additive()?;
            expr = Expr::Binary {
                loc,
                op,
                lhs: Box::new(expr),
                rhs: Box::new(rhs),
            };
        }
        Ok(expr)
    }

    fn parse_additive(&mut self) -> PResult<Expr> {
        let mut expr = self.parse_multiplicative()?;
        while matches!(self.peek().kind, TokenKind::Plus | TokenKind::Minus) {
            let op = self.advance().kind;
            let loc = self.previous().loc.clone();
            let rhs = self.parse_multiplicative()?;
            expr = Expr::Binary {
                loc,
                op,
                lhs: Box::new(expr),
                rhs: Box::new(rhs),
            };
        }
        Ok(expr)
    }

    fn parse_multiplicative(&mut self) -> PResult<Expr> {
        let mut expr = self.parse_unary()?;
        while matches!(
            self.peek().kind,
            TokenKind::Star | TokenKind::Slash | TokenKind::Percent
        ) {
            let op = self.advance().kind;
            let loc = self.previous().loc.clone();
            let rhs = self.parse_unary()?;
            expr = Expr::Binary {
                loc,
                op,
                lhs: Box::new(expr),
                rhs: Box::new(rhs),
            };
        }
        Ok(expr)
    }

    fn parse_unary(&mut self) -> PResult<Expr> {
        if matches!(
            self.peek().kind,
            TokenKind::Minus | TokenKind::Bang | TokenKind::Tilde | TokenKind::Amp | TokenKind::Star
        ) {
            let tok = self.advance().clone();
            let operand = self.parse_unary()?;
            return Ok(Expr::Unary {
                loc: tok.loc,
                op: tok.kind,
                operand: Box::new(operand),
            });
        }
        self.parse_postfix()
    }

    fn parse_postfix(&mut self) -> PResult<Expr> {
        let mut expr = self.parse_primary()?;
        loop {
            if self.match_tok(TokenKind::LParen) {
                let loc = self.previous().loc.clone();
                let mut args = Vec::new();
                let mut arg_names = Vec::new();
                let mut has_named = false;
                let prev_sup = self.suppress_struct_lit;
                let prev_tern = self.ternary_then_depth;
                self.suppress_struct_lit = false;
                self.ternary_then_depth = 0;
                let list_res = (|| -> PResult<()> {
                    if !self.check(TokenKind::RParen) {
                        loop {
                            let arg_name = if self.check(TokenKind::Ident)
                                && self.peek_n(1).kind == TokenKind::Colon
                            {
                                let n = self.advance().lexeme.clone();
                                self.advance();
                                has_named = true;
                                n
                            } else {
                                String::new()
                            };
                            arg_names.push(arg_name);
                            args.push(self.parse_expr()?);
                            if !self.match_tok(TokenKind::Comma) {
                                break;
                            }
                        }
                    }
                    Ok(())
                })();
                self.suppress_struct_lit = prev_sup;
                self.ternary_then_depth = prev_tern;
                list_res?;
                self.expect(TokenKind::RParen, "Expected ')' after argument list")?;
                if !has_named {
                    arg_names.clear();
                }
                expr = Expr::Call {
                    loc,
                    callee: Box::new(expr),
                    args,
                    arg_names,
                };
            } else if self.match_tok(TokenKind::Dot) {
                let loc = self.previous().loc.clone();
                let mem_name = if matches!(
                    self.peek().kind,
                    TokenKind::Ident | TokenKind::KwAlavu | TokenKind::IntLit
                ) {
                    self.advance().lexeme.clone()
                } else {
                    let l = self.peek().loc.clone();
                    self.report_error(l, "Expected member name after '.'", "");
                    return Err(());
                };
                if let Expr::Ident {
                    loc: q_loc,
                    name: q_name,
                    type_args: q_targs,
                } = &expr
                {
                    if q_targs.is_empty() && !mem_name.as_bytes()[0].is_ascii_digit() {
                        let saved_pos = self.pos;
                        let saved_errs = self.errors.len();
                        let type_args = if self.check(TokenKind::Lt) {
                            self.try_parse_type_arg_list()
                        } else {
                            Vec::new()
                        };
                        if self.is_struct_lit_ahead() {
                            let fields = self.parse_struct_lit_fields()?;
                            expr = Expr::StructLit {
                                loc: q_loc.clone(),
                                qualifier: q_name.clone(),
                                type_name: mem_name,
                                type_args,
                                fields,
                            };
                            continue;
                        }
                        self.pos = saved_pos;
                        self.errors.truncate(saved_errs);
                    }
                }
                let mut mem_targs = Vec::new();
                if self.check(TokenKind::Lt) {
                    let saved_pos = self.pos;
                    let saved_errs = self.errors.len();
                    let cand = self.try_parse_type_arg_list();
                    if !cand.is_empty() && self.check(TokenKind::LParen) {
                        mem_targs = cand;
                    } else {
                        self.pos = saved_pos;
                        self.errors.truncate(saved_errs);
                    }
                }
                expr = Expr::Member {
                    loc,
                    object: Box::new(expr),
                    member: mem_name,
                    type_args: mem_targs,
                };
            } else if self.match_tok(TokenKind::LBracket) {
                let loc = self.previous().loc.clone();
                let prev_sup = self.suppress_struct_lit;
                let prev_tern = self.ternary_then_depth;
                self.suppress_struct_lit = false;
                self.ternary_then_depth = 0;
                let res = (|| -> PResult<Expr> {
                    let start = if !self.check(TokenKind::DotDot) {
                        Some(Box::new(self.parse_expr()?))
                    } else {
                        None
                    };
                    if self.match_tok(TokenKind::DotDot) {
                        let end = if !self.check(TokenKind::RBracket) {
                            Some(Box::new(self.parse_expr()?))
                        } else {
                            None
                        };
                        Ok(Expr::Slice {
                            loc,
                            target: Box::new(expr),
                            start,
                            end,
                        })
                    } else {
                        Ok(Expr::Index {
                            loc,
                            array: Box::new(expr),
                            index: start.unwrap(),
                        })
                    }
                })();
                self.suppress_struct_lit = prev_sup;
                self.ternary_then_depth = prev_tern;
                expr = res?;
                self.expect(TokenKind::RBracket, "Expected ']'")?;
            } else if self.check(TokenKind::Question) && !self.has_ternary_colon_ahead() {
                let loc = self.advance().loc.clone();
                expr = Expr::Try {
                    loc,
                    expr: Box::new(expr),
                };
            } else {
                break;
            }
        }
        Ok(expr)
    }

    fn is_arrow_lambda_ahead(&self) -> bool {
        if !self.check(TokenKind::LParen) {
            return false;
        }
        let mut i = 1usize;
        if self.peek_n(i).kind != TokenKind::RParen {
            loop {
                if self.peek_n(i).kind != TokenKind::Ident {
                    return false;
                }
                i += 1;
                if self.peek_n(i).kind == TokenKind::Colon {
                    i += 1;
                    let (mut paren_d, mut angle_d, mut brack_d) = (0i32, 0i32, 0i32);
                    loop {
                        let k = self.peek_n(i).kind;
                        if k == TokenKind::EndOfFile {
                            return false;
                        }
                        if paren_d == 0
                            && angle_d == 0
                            && brack_d == 0
                            && matches!(k, TokenKind::Comma | TokenKind::RParen)
                        {
                            break;
                        }
                        match k {
                            TokenKind::LParen => paren_d += 1,
                            TokenKind::RParen => {
                                if paren_d > 0 {
                                    paren_d -= 1;
                                } else {
                                    break;
                                }
                            }
                            TokenKind::Lt => angle_d += 1,
                            TokenKind::Gt => angle_d = (angle_d - 1).max(0),
                            TokenKind::Shr => angle_d = (angle_d - 2).max(0),
                            TokenKind::LBracket => brack_d += 1,
                            TokenKind::RBracket => brack_d = (brack_d - 1).max(0),
                            _ => {}
                        }
                        i += 1;
                    }
                }
                if self.peek_n(i).kind == TokenKind::Comma {
                    i += 1;
                    continue;
                }
                if self.peek_n(i).kind == TokenKind::RParen {
                    break;
                }
                return false;
            }
        }
        i += 1; // ')'
        if self.peek_n(i).kind == TokenKind::FatArrow {
            return true;
        }
        if self.peek_n(i).kind == TokenKind::Colon {
            i += 1;
            let (mut paren_d, mut angle_d, mut brack_d) = (0i32, 0i32, 0i32);
            loop {
                let k = self.peek_n(i).kind;
                if k == TokenKind::EndOfFile {
                    return false;
                }
                if paren_d == 0 && angle_d == 0 && brack_d == 0 {
                    if k == TokenKind::FatArrow {
                        return true;
                    }
                    if matches!(
                        k,
                        TokenKind::Semicolon
                            | TokenKind::Comma
                            | TokenKind::RParen
                            | TokenKind::LBrace
                    ) {
                        return false;
                    }
                }
                match k {
                    TokenKind::LParen => paren_d += 1,
                    TokenKind::RParen => paren_d = (paren_d - 1).max(0),
                    TokenKind::Lt => angle_d += 1,
                    TokenKind::Gt => angle_d = (angle_d - 1).max(0),
                    TokenKind::Shr => angle_d = (angle_d - 2).max(0),
                    TokenKind::LBracket => brack_d += 1,
                    TokenKind::RBracket => brack_d = (brack_d - 1).max(0),
                    _ => {}
                }
                i += 1;
            }
        }
        false
    }

    fn parse_primary(&mut self) -> PResult<Expr> {
        let tok = self.peek().clone();
        if self.match_tok(TokenKind::IntLit) {
            return Ok(Expr::IntLit {
                loc: tok.loc,
                value: tok.int_val,
                suffix_type: tok.suffix_kind,
            });
        }
        if self.match_tok(TokenKind::FloatLit) {
            return Ok(Expr::FloatLit {
                loc: tok.loc,
                value: tok.float_val,
                suffix_type: tok.suffix_kind,
            });
        }
        if self.match_tok(TokenKind::CharLit) {
            return Ok(Expr::CharLit {
                loc: tok.loc,
                value: tok.char_val,
            });
        }
        if self.match_tok(TokenKind::StringLit) {
            return Ok(Expr::StringLit {
                loc: tok.loc,
                value: tok.str_val,
            });
        }
        if self.match_tok(TokenKind::InterpStart) {
            let mut literals = vec![tok.str_val];
            let mut exprs = Vec::new();
            while !self.is_at_end() {
                exprs.push(self.parse_expr()?);
                if self.match_tok(TokenKind::InterpMid) {
                    literals.push(self.previous().str_val.clone());
                } else {
                    let end_tok = self.expect(
                        TokenKind::InterpEnd,
                        "Expected '}' and closing string in interpolated string",
                    )?;
                    literals.push(end_tok.str_val);
                    break;
                }
            }
            return Ok(Expr::InterpString {
                loc: tok.loc,
                literals,
                exprs,
            });
        }
        if self.match_tok(TokenKind::KwAam) {
            return Ok(Expr::BoolLit {
                loc: tok.loc,
                value: true,
            });
        }
        if self.match_tok(TokenKind::KwIllai) {
            return Ok(Expr::BoolLit {
                loc: tok.loc,
                value: false,
            });
        }
        if self.match_tok(TokenKind::KwVerumai) {
            return Ok(Expr::NullLit { loc: tok.loc });
        }
        if self.match_tok(TokenKind::KwSuya) {
            return Ok(Expr::This { loc: tok.loc });
        }
        if matches!(
            self.peek().kind,
            TokenKind::KwSorgal | TokenKind::KwV4f32 | TokenKind::KwV4f64 | TokenKind::KwV4i32
        ) && self.peek_n(1).kind == TokenKind::Bang
            && self.peek_n(2).kind == TokenKind::LParen
        {
            let mname = self.advance().lexeme.clone();
            self.advance(); // '!'
            self.advance(); // '('
            let mut args = Vec::new();
            if !self.check(TokenKind::RParen) {
                loop {
                    args.push(self.parse_expr()?);
                    if !self.match_tok(TokenKind::Comma) {
                        break;
                    }
                }
            }
            self.expect(TokenKind::RParen, "Expected ')' after macro arguments")?;
            return Ok(Expr::MacroCall {
                loc: tok.loc,
                name: mname,
                args,
                type_args: Vec::new(),
            });
        }
        if self.check(TokenKind::LBrace) {
            let blk = self.parse_block()?;
            return Ok(Expr::BlockExpr {
                loc: tok.loc,
                block: Box::new(blk),
            });
        }
        if self.check(TokenKind::At) {
            let cond_loc = self.peek().loc.clone();
            let (cond, let_pat) = self.parse_cond_marker()?;
            self.expect(
                TokenKind::KwEnil,
                "Expected 'enil' after '@(...)' in conditional expression",
            )?;
            let if_stmt = self.parse_if_stmt(cond, cond_loc, let_pat)?;
            return Ok(Expr::IfExpr {
                loc: tok.loc,
                if_stmt: Box::new(if_stmt),
            });
        }
        if self.check(TokenKind::KwPoruthu) {
            let ms = self.parse_match_stmt()?;
            return Ok(Expr::MatchExpr {
                loc: tok.loc,
                match_stmt: Box::new(ms),
            });
        }
        if self.check(TokenKind::Ident) {
            if self.peek_n(1).kind == TokenKind::FatArrow {
                let pname = self.advance().lexeme.clone();
                self.advance(); // '=>'
                let expr_loc = self.peek().loc.clone();
                let ret_expr = self.parse_expr()?;
                return Ok(Expr::Lambda {
                    loc: tok.loc,
                    params: vec![(pname, None)],
                    return_type: None,
                    body: Box::new(BlockStmt {
                        loc: expr_loc.clone(),
                        statements: vec![Stmt::Return {
                            loc: expr_loc,
                            value: Some(ret_expr),
                        }],
                        tail_expr: None,
                    }),
                });
            }
            let name = self.advance().lexeme.clone();
            if self.match_tok(TokenKind::Bang) {
                self.expect(TokenKind::LParen, "Expected '(' after macro '!'")?;
                let mut args = Vec::new();
                let mut type_args = Vec::new();
                if (name == "type_name" || name == "field_count") && !self.check(TokenKind::RParen) {
                    let is_bare_expr = self.check(TokenKind::Ident)
                        && !matches!(
                            self.peek_n(1).kind,
                            TokenKind::RParen | TokenKind::Lt | TokenKind::Dot
                        );
                    let saved_pos = self.pos;
                    let saved_errs = self.errors.len();
                    if !is_bare_expr && self.check(TokenKind::Ident) {
                        if let Ok(tn) = self.parse_type() {
                            if self.check(TokenKind::RParen) {
                                type_args.push(tn);
                            } else {
                                self.pos = saved_pos;
                                self.errors.truncate(saved_errs);
                                args.push(self.parse_expr()?);
                            }
                        } else {
                            self.pos = saved_pos;
                            self.errors.truncate(saved_errs);
                            args.push(self.parse_expr()?);
                        }
                    } else if is_bare_expr {
                        args.push(self.parse_expr()?);
                    } else {
                        match self.parse_expr() {
                            Ok(e) => args.push(e),
                            Err(_) => {
                                self.pos = saved_pos;
                                self.errors.truncate(saved_errs);
                                type_args.push(self.parse_type()?);
                            }
                        }
                    }
                } else if !self.check(TokenKind::RParen) {
                    loop {
                        args.push(self.parse_expr()?);
                        if !self.match_tok(TokenKind::Comma) {
                            break;
                        }
                    }
                }
                self.expect(TokenKind::RParen, "Expected ')' after macro arguments")?;
                return Ok(Expr::MacroCall {
                    loc: tok.loc,
                    name,
                    args,
                    type_args,
                });
            }
            let type_args = if self.check(TokenKind::Lt) {
                self.try_parse_type_arg_list()
            } else {
                Vec::new()
            };
            if self.is_struct_lit_ahead() {
                let fields = self.parse_struct_lit_fields()?;
                return Ok(Expr::StructLit {
                    loc: tok.loc,
                    qualifier: String::new(),
                    type_name: name,
                    type_args,
                    fields,
                });
            }
            return Ok(Expr::Ident {
                loc: tok.loc,
                name,
                type_args,
            });
        }
        if self.is_arrow_lambda_ahead() {
            self.expect(TokenKind::LParen, "Expected '('")?;
            let mut params = Vec::new();
            if !self.check(TokenKind::RParen) {
                loop {
                    let pname = self.expect(TokenKind::Ident, "Expected lambda param name")?.lexeme;
                    let pty = if self.match_tok(TokenKind::Colon) {
                        Some(self.parse_type()?)
                    } else {
                        None
                    };
                    params.push((pname, pty));
                    if !self.match_tok(TokenKind::Comma) {
                        break;
                    }
                }
            }
            self.expect(TokenKind::RParen, "Expected ')'")?;
            let return_type = if self.match_tok(TokenKind::Colon) {
                Some(self.parse_type()?)
            } else {
                None
            };
            self.expect(TokenKind::FatArrow, "Expected '=>' in arrow lambda")?;
            let expr_loc = self.peek().loc.clone();
            let ret_expr = self.parse_expr()?;
            return Ok(Expr::Lambda {
                loc: tok.loc,
                params,
                return_type,
                body: Box::new(BlockStmt {
                    loc: expr_loc.clone(),
                    statements: vec![Stmt::Return {
                        loc: expr_loc,
                        value: Some(ret_expr),
                    }],
                    tail_expr: None,
                }),
            });
        }
        if self.match_tok(TokenKind::LParen) {
            let prev_sup = self.suppress_struct_lit;
            let prev_tern = self.ternary_then_depth;
            self.suppress_struct_lit = false;
            self.ternary_then_depth = 0;
            let res = (|| -> PResult<Expr> {
                let inner = self.parse_expr()?;
                if self.match_tok(TokenKind::Comma) {
                    let mut elems = vec![inner];
                    if !self.check(TokenKind::RParen) {
                        loop {
                            elems.push(self.parse_expr()?);
                            if !self.match_tok(TokenKind::Comma) {
                                break;
                            }
                        }
                    }
                    Ok(Expr::TupleLit {
                        loc: tok.loc,
                        elements: elems,
                    })
                } else {
                    Ok(inner)
                }
            })();
            self.suppress_struct_lit = prev_sup;
            self.ternary_then_depth = prev_tern;
            let val = res?;
            self.expect(TokenKind::RParen, "Expected ')' after expression")?;
            return Ok(val);
        }
        if self.match_tok(TokenKind::LBracket) {
            let prev_sup = self.suppress_struct_lit;
            let prev_tern = self.ternary_then_depth;
            self.suppress_struct_lit = false;
            self.ternary_then_depth = 0;
            let mut elems = Vec::new();
            let mut repeat_count = None;
            let res = (|| -> PResult<()> {
                if !self.check(TokenKind::RBracket) {
                    elems.push(self.parse_expr()?);
                    if self.match_tok(TokenKind::Semicolon) {
                        repeat_count = Some(Box::new(self.parse_expr()?));
                    } else {
                        while self.match_tok(TokenKind::Comma) {
                            if self.check(TokenKind::RBracket) {
                                break;
                            }
                            elems.push(self.parse_expr()?);
                        }
                    }
                }
                Ok(())
            })();
            self.suppress_struct_lit = prev_sup;
            self.ternary_then_depth = prev_tern;
            res?;
            self.expect(TokenKind::RBracket, "Expected ']' at end of array literal")?;
            return Ok(Expr::ArrayLit {
                loc: tok.loc,
                elements: elems,
                repeat_count,
            });
        }
        if self.match_tok(TokenKind::KwAlavuOf) {
            self.expect(TokenKind::LParen, "Expected '(' after 'alavu_of'")?;
            let ty = self.parse_type()?;
            self.expect(TokenKind::RParen, "Expected ')' after type in 'alavu_of'")?;
            return Ok(Expr::SizeOf {
                loc: tok.loc,
                target_type: ty,
            });
        }
        if self.match_tok(TokenKind::KwSeyal) {
            self.expect(TokenKind::LParen, "Expected '(' after 'seyal' in lambda")?;
            let mut params = Vec::new();
            if !self.check(TokenKind::RParen) {
                loop {
                    let pname = self.expect(TokenKind::Ident, "Expected parameter name")?.lexeme;
                    let pty = if self.match_tok(TokenKind::Colon) {
                        Some(self.parse_type()?)
                    } else {
                        None
                    };
                    params.push((pname, pty));
                    if !self.match_tok(TokenKind::Comma) {
                        break;
                    }
                }
            }
            self.expect(TokenKind::RParen, "Expected ')' after lambda parameters")?;
            let return_type = if self.match_tok(TokenKind::Colon) {
                Some(self.parse_type()?)
            } else {
                None
            };
            let body = if self.match_tok(TokenKind::FatArrow) {
                let expr_loc = self.peek().loc.clone();
                let ret_expr = self.parse_expr()?;
                BlockStmt {
                    loc: expr_loc.clone(),
                    statements: vec![Stmt::Return {
                        loc: expr_loc,
                        value: Some(ret_expr),
                    }],
                    tail_expr: None,
                }
            } else {
                self.parse_block()?
            };
            return Ok(Expr::Lambda {
                loc: tok.loc,
                params,
                return_type,
                body: Box::new(body),
            });
        }

        self.report_error(
            tok.loc,
            format!("Expected expression (found '{}')", tok.lexeme),
            "",
        );
        Err(())
    }
}

enum StmtOrTail {
    Stmt(Stmt),
    Tail(Expr),
}

#[cfg(test)]
mod tests {
    use super::*;
    use iyal_lexer::Lexer;

    fn parse_ok(src: &str) -> Program {
        let mut lex = Lexer::new(src, "<t>");
        let toks = lex.tokenize_all();
        assert!(!lex.has_errors(), "lex errors: {:?}", lex.errors());
        let mut p = Parser::new(toks);
        let prog = p.parse_program();
        assert!(!p.has_errors(), "parse errors: {:?}", p.errors());
        prog
    }

    #[test]
    fn parses_nested_generics_shorthand_struct_and_labeled_if_edge() {
        let prog = parse_ok(
            r#"
vagai Box<T> kattamaippu { v : T; }
seyal thodakkam() : en64 {
    edu x : Box<Box<en64>> = Box<Box<en64>> { v: Box<en64> { v: 1 } };
    edu v := 10;
    edu sh := Box<en64> { v };
    @(sh.v > 0) enil { v = 11; }
    @outer: ovvondraga i ul 0..3 {
        mudivil? { niruthu @outer; }
    }
    thiruppu 0;
}
"#,
        );
        assert_eq!(prog.declarations.len(), 2);
    }

    #[test]
    fn parses_v18_patterns_expr_blocks_and_try_ternary() {
        let prog = parse_ok(
            r#"
seyal demo(ok : boolium) : en64 {
    edu Ok((a, _)) := ok ? get() : Err(1) illayanil { thiruppu -1; };
    edu b := @(edu Ulladhu(z) := read()) enil { z } illayanil { 0 };
    edu arr := [0u8; 32];
    thiruppu b;
}
"#,
        );
        assert_eq!(prog.declarations.len(), 1);
    }
}
