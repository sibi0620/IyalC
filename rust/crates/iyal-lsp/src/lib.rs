pub mod json;

use std::collections::HashMap;
use iyal_ast::ast::resolve_target_os_arch;
use iyal_ast::token::{Token, TokenKind};
use iyal_fmt::format_iyal_source;
use iyal_lexer::Lexer;
use iyal_parser::Parser;
use iyal_sema::{ModuleLoader, SemaOutput, SemanticAnalyzer};
use json::{parse_json, Json};

#[derive(Clone, Debug)]
pub struct DocState {
    pub uri: String,
    pub path: String,
    pub text: String,
    pub line_starts: Vec<usize>,
    pub tokens: Vec<Token>,
    pub sema: Option<SemaOutput>,
}

pub struct LspServer {
    pub docs: HashMap<String, DocState>,
    pub shutdown_requested: bool,
    pub exit_requested: bool,
}

impl Default for LspServer {
    fn default() -> Self {
        Self::new()
    }
}

impl LspServer {
    pub fn new() -> Self {
        Self {
            docs: HashMap::new(),
            shutdown_requested: false,
            exit_requested: false,
        }
    }

    pub fn handle_raw(&mut self, payload: &str) -> Vec<Json> {
        match parse_json(payload) {
            Ok(msg) => self.handle_message(&msg),
            Err(_) => Vec::new(),
        }
    }

    pub fn handle_message(&mut self, msg: &Json) -> Vec<Json> {
        let method = msg.get_str("method").unwrap_or("");
        let id = msg.get("id").cloned();
        let params = msg.get("params").cloned().unwrap_or(Json::Null);

        match method {
            "initialize" => {
                let result = Json::obj([
                    (
                        "capabilities",
                        Json::obj([
                            ("textDocumentSync", Json::Int(1)),
                            ("hoverProvider", Json::Bool(true)),
                            ("definitionProvider", Json::Bool(true)),
                            ("documentSymbolProvider", Json::Bool(true)),
                            ("documentFormattingProvider", Json::Bool(true)),
                            ("inlayHintProvider", Json::Bool(true)),
                            (
                                "completionProvider",
                                Json::obj([(
                                    "triggerCharacters",
                                    Json::Arr(vec![Json::Str(".".into()), Json::Str(":".into())]),
                                )]),
                            ),
                            (
                                "signatureHelpProvider",
                                Json::obj([(
                                    "triggerCharacters",
                                    Json::Arr(vec![Json::Str("(".into()), Json::Str(",".into())]),
                                )]),
                            ),
                            (
                                "semanticTokensProvider",
                                Json::obj([
                                    (
                                        "legend",
                                        Json::obj([
                                            (
                                                "tokenTypes",
                                                Json::Arr(vec![
                                                    Json::Str("keyword".into()),
                                                    Json::Str("type".into()),
                                                    Json::Str("function".into()),
                                                    Json::Str("variable".into()),
                                                    Json::Str("string".into()),
                                                    Json::Str("number".into()),
                                                    Json::Str("operator".into()),
                                                    Json::Str("comment".into()),
                                                ]),
                                            ),
                                            ("tokenModifiers", Json::Arr(vec![])),
                                        ]),
                                    ),
                                    ("full", Json::Bool(true)),
                                ]),
                            ),
                            ("codeActionProvider", Json::Bool(true)),
                        ]),
                    ),
                    (
                        "serverInfo",
                        Json::obj([
                            ("name", Json::Str("iyal-lsp".into())),
                            ("version", Json::Str("0.18.1".into())),
                        ]),
                    ),
                ]);
                vec![make_response(id, result)]
            }
            "initialized" => Vec::new(),
            "shutdown" => {
                self.shutdown_requested = true;
                vec![make_response(id, Json::Null)]
            }
            "exit" => {
                self.exit_requested = true;
                Vec::new()
            }
            "textDocument/didOpen" => {
                if let Some(td) = params.get("textDocument") {
                    let uri = td.get_str("uri").unwrap_or("").to_string();
                    let text = td.get_str("text").unwrap_or("").to_string();
                    self.analyze_doc(&uri, &text)
                } else {
                    Vec::new()
                }
            }
            "textDocument/didChange" => {
                let uri = params
                    .get("textDocument")
                    .and_then(|t| t.get_str("uri"))
                    .unwrap_or("")
                    .to_string();
                let text = params
                    .get("contentChanges")
                    .and_then(|c| match c {
                        Json::Arr(arr) => arr.last().and_then(|item| item.get_str("text")),
                        _ => None,
                    })
                    .unwrap_or("")
                    .to_string();
                self.analyze_doc(&uri, &text)
            }
            "textDocument/didSave" => {
                let uri = params
                    .get("textDocument")
                    .and_then(|t| t.get_str("uri"))
                    .unwrap_or("")
                    .to_string();
                let mut out = Vec::new();
                if let Some(doc) = self.docs.get(&uri).cloned() {
                    out.extend(self.analyze_doc(&doc.uri, &doc.text));
                }
                // Targeted refresh for other open docs importing this file
                let others: Vec<(String, String)> = self
                    .docs
                    .iter()
                    .filter(|(u, _)| *u != &uri)
                    .map(|(u, d)| (u.clone(), d.text.clone()))
                    .collect();
                for (ou, ot) in others {
                    out.extend(self.analyze_doc(&ou, &ot));
                }
                out
            }
            "textDocument/didClose" => {
                if let Some(uri) = params.get("textDocument").and_then(|t| t.get_str("uri")) {
                    self.docs.remove(uri);
                }
                Vec::new()
            }
            "textDocument/hover" => {
                let res = self.handle_hover(&params);
                vec![make_response(id, res)]
            }
            "textDocument/definition" => {
                let res = self.handle_definition(&params);
                vec![make_response(id, res)]
            }
            "textDocument/completion" => {
                let res = self.handle_completion(&params);
                vec![make_response(id, res)]
            }
            "textDocument/documentSymbol" => {
                let res = self.handle_document_symbols(&params);
                vec![make_response(id, res)]
            }
            "textDocument/formatting" => {
                let res = self.handle_formatting(&params);
                vec![make_response(id, res)]
            }
            "textDocument/inlayHint" => {
                let res = self.handle_inlay_hints(&params);
                vec![make_response(id, res)]
            }
            "textDocument/semanticTokens/full" => {
                let res = self.handle_semantic_tokens(&params);
                vec![make_response(id, res)]
            }
            "textDocument/codeAction" => vec![make_response(id, Json::Arr(Vec::new()))],
            "textDocument/signatureHelp" => {
                let res = self.handle_signature_help(&params);
                vec![make_response(id, res)]
            }
            _ => {
                if id.is_some() {
                    vec![make_response(id, Json::Null)]
                } else {
                    Vec::new()
                }
            }
        }
    }

    fn analyze_doc(&mut self, uri: &str, text: &str) -> Vec<Json> {
        let path = uri_to_path(uri);
        let line_starts = compute_line_starts(text);

        let mut lex = Lexer::new(text, &path);
        let tokens = lex.tokenize_all();
        let mut diag_items: Vec<Json> = Vec::new();

        for le in lex.errors() {
            diag_items.push(make_lsp_diag(
                le.loc.line.saturating_sub(1),
                utf8_col_to_utf16(text, &line_starts, le.loc.line, le.loc.column),
                le.loc.length as u32,
                1,
                &le.message,
            ));
        }

        let mut parser = Parser::new(tokens.clone());
        let prog = parser.parse_program();
        for pe in parser.errors() {
            diag_items.push(make_lsp_diag(
                pe.loc.line.saturating_sub(1),
                utf8_col_to_utf16(text, &line_starts, pe.loc.line, pe.loc.column),
                pe.loc.length.max(1) as u32,
                1,
                &pe.message,
            ));
        }

        let (os, arch) = resolve_target_os_arch("");
        let mut loader = ModuleLoader::new(os.to_string(), arch.to_string());
        let sema = SemanticAnalyzer::new(path.clone(), text.to_string(), "");
        let sema_out = sema.analyze(&prog, &path, &mut loader);

        for d in &sema_out.diagnostics {
            if d.loc.filename.is_empty() || same_path(&d.loc.filename, &path) {
                let sev = if d.is_warning { 2 } else { 1 };
                diag_items.push(make_lsp_diag(
                    d.loc.line.saturating_sub(1),
                    utf8_col_to_utf16(text, &line_starts, d.loc.line, d.loc.column),
                    d.loc.length.max(1) as u32,
                    sev,
                    &d.message,
                ));
            }
        }

        self.docs.insert(
            uri.to_string(),
            DocState {
                uri: uri.to_string(),
                path,
                text: text.to_string(),
                line_starts,
                tokens,
                sema: Some(sema_out),
            },
        );

        vec![Json::obj([
            ("jsonrpc", Json::Str("2.0".into())),
            ("method", Json::Str("textDocument/publishDiagnostics".into())),
            (
                "params",
                Json::obj([
                    ("uri", Json::Str(uri.to_string())),
                    ("diagnostics", Json::Arr(diag_items)),
                ]),
            ),
        ])]
    }

    fn doc_and_pos<'a>(&'a self, params: &Json) -> Option<(&'a DocState, u32, u32)> {
        let uri = params.get("textDocument").and_then(|t| t.get_str("uri"))?;
        let doc = self.docs.get(uri)?;
        let pos = params.get("position")?;
        let line0 = pos.get("line").and_then(|v| v.as_u32())?;
        let col_u16 = pos.get("character").and_then(|v| v.as_u32())?;
        Some((doc, line0 + 1, utf16_col_to_utf8(&doc.text, &doc.line_starts, line0 + 1, col_u16)))
    }

    fn token_at<'a>(doc: &'a DocState, line: u32, col: u32) -> Option<&'a Token> {
        doc.tokens.iter().find(|t| {
            t.loc.line == line && col >= t.loc.column && col < t.loc.column + t.loc.length.max(1) as u32
        })
    }

    fn handle_hover(&self, params: &Json) -> Json {
        let Some((doc, line, col)) = self.doc_and_pos(params) else { return Json::Null };
        let Some(tok) = Self::token_at(doc, line, col) else { return Json::Null };
        let word = tok.lexeme.trim_end_matches('!');

        if let Some(doc_text) = builtin_hover_doc(word) {
            return make_hover(doc_text);
        }

        if let Some(sema) = &doc.sema {
            if let Some(sig) = sema.funcs.get(word) {
                return make_hover(&format!("```iyal\nseyal {} : {}\n```", word, sig.func_type.display_name()));
            }
            if let Some(si) = sema.structs.get(word) {
                let fields: Vec<String> = si.fields.iter().map(|f| format!("  {}: {}", f.name, f.field_type)).collect();
                return make_hover(&format!("```iyal\nvagai {} kattamaippu {{\n{}\n}}\n```", si.name, fields.join("\n")));
            }
            if let Some(ei) = sema.enums.get(word) {
                let vars: Vec<String> = ei.variants.iter().map(|v| format!("  {}", v.name)).collect();
                return make_hover(&format!("```iyal\nvagai {} pattiyal {{\n{}\n}}\n```", ei.name, vars.join("\n")));
            }
            if let Some(ci) = sema.classes.get(word) {
                return make_hover(&format!("```iyal\nvagai {} vaguppu ({} fields, {} methods)\n```", ci.name, ci.fields.len(), ci.methods.len()));
            }
            if let Some((ty, is_const, _)) = sema.globals.get(word) {
                let kw = if *is_const { "maradha" } else { "edu" };
                return make_hover(&format!("```iyal\n{} {} : {}\n```", kw, word, ty.display_name()));
            }
            for ((_, off, _), ty) in &sema.var_types {
                if *off == tok.loc.offset {
                    return make_hover(&format!("```iyal\n{} : {}\n```", word, ty.display_name()));
                }
            }
            for ((_, off, len, _), ty) in &sema.expr_types {
                if tok.loc.offset >= *off && tok.loc.offset < *off + *len && !ty.is_unknown() {
                    return make_hover(&format!("```iyal\n{} : {}\n```", word, ty.display_name()));
                }
            }
        }
        Json::Null
    }

    fn handle_definition(&self, params: &Json) -> Json {
        let Some((doc, line, col)) = self.doc_and_pos(params) else { return Json::Null };
        let Some(tok) = Self::token_at(doc, line, col) else { return Json::Null };
        let word = tok.lexeme.trim_end_matches('!');
        let Some(sema) = &doc.sema else { return Json::Null };

        if let Some(def) = sema.symbol_defs.iter().find(|d| d.name == word) {
            let l0 = def.loc.line.saturating_sub(1);
            let c0 = def.loc.column.saturating_sub(1);
            let target_uri = if def.loc.filename.is_empty() {
                doc.uri.clone()
            } else {
                path_to_uri(&def.loc.filename)
            };
            return Json::obj([
                ("uri", Json::Str(target_uri)),
                (
                    "range",
                    Json::obj([
                        ("start", Json::obj([("line", Json::Int(l0 as i64)), ("character", Json::Int(c0 as i64))])),
                        (
                            "end",
                            Json::obj([
                                ("line", Json::Int(l0 as i64)),
                                ("character", Json::Int((c0 + def.loc.length as u32) as i64)),
                            ]),
                        ),
                    ]),
                ),
            ]);
        }
        Json::Null
    }

    fn handle_completion(&self, params: &Json) -> Json {
        let uri = params.get("textDocument").and_then(|t| t.get_str("uri")).unwrap_or("");
        let mut items = Vec::new();
        for kw in [
            "seyal", "thodakkam", "vagai", "kattamaippu", "pattiyal", "vaguppu", "thoguppu",
            "edu", "maari", "maradha", "enil", "allathu", "illayanil", "varai", "sei",
            "ovvoru", "ovvondraga", "poruthu", "nilai", "matravai", "thiruppu", "niruthu",
            "thodaru", "serku", "veliyil", "mudivil", "pothu", "thani", "uruvakku", "azhi",
            "suya", "ul", "aaga", "alavu_of", "aam", "illai", "verumai", "inmai", "en64",
            "en32", "uen64", "thasam64", "boolium", "ezhuthu", "sorgal", "format!",
            "type_name!", "field_count!", "urudhi!", "achidu", "achiduVari",
        ] {
            items.push(Json::obj([("label", Json::Str(kw.into())), ("kind", Json::Int(14))]));
        }
        if let Some(doc) = self.docs.get(uri) {
            if let Some(sema) = &doc.sema {
                for def in &sema.symbol_defs {
                    let kind = match def.kind.as_str() {
                        "function" | "extern" => 3,
                        "struct" | "class" => 22,
                        "enum" => 13,
                        _ => 6,
                    };
                    items.push(Json::obj([
                        ("label", Json::Str(def.name.clone())),
                        ("kind", Json::Int(kind)),
                        ("detail", Json::Str(def.detail.clone())),
                    ]));
                }
            }
        }
        Json::Arr(items)
    }

    fn handle_document_symbols(&self, params: &Json) -> Json {
        let uri = params.get("textDocument").and_then(|t| t.get_str("uri")).unwrap_or("");
        let Some(doc) = self.docs.get(uri) else { return Json::Arr(Vec::new()) };
        let Some(sema) = &doc.sema else { return Json::Arr(Vec::new()) };
        let mut syms = Vec::new();
        for def in &sema.symbol_defs {
            if same_path(&def.loc.filename, &doc.path) {
                let l0 = def.loc.line.saturating_sub(1) as i64;
                let c0 = def.loc.column.saturating_sub(1) as i64;
                let kind = match def.kind.as_str() {
                    "function" => 12,
                    "struct" => 23,
                    "enum" => 10,
                    "class" => 5,
                    "interface" => 11,
                    _ => 13,
                };
                let rng = Json::obj([
                    ("start", Json::obj([("line", Json::Int(l0)), ("character", Json::Int(c0))])),
                    ("end", Json::obj([("line", Json::Int(l0)), ("character", Json::Int(c0 + def.loc.length as i64))])),
                ]);
                syms.push(Json::obj([
                    ("name", Json::Str(def.name.clone())),
                    ("kind", Json::Int(kind)),
                    ("range", rng.clone()),
                    ("selectionRange", rng),
                ]));
            }
        }
        Json::Arr(syms)
    }

    fn handle_formatting(&self, params: &Json) -> Json {
        let uri = params.get("textDocument").and_then(|t| t.get_str("uri")).unwrap_or("");
        let Some(doc) = self.docs.get(uri) else { return Json::Arr(Vec::new()) };
        let formatted = format_iyal_source(&doc.text);
        let lines = doc.text.lines().count() as i64 + 1;
        Json::Arr(vec![Json::obj([
            (
                "range",
                Json::obj([
                    ("start", Json::obj([("line", Json::Int(0)), ("character", Json::Int(0))])),
                    ("end", Json::obj([("line", Json::Int(lines)), ("character", Json::Int(0))])),
                ]),
            ),
            ("newText", Json::Str(formatted)),
        ])])
    }

    fn handle_inlay_hints(&self, params: &Json) -> Json {
        let uri = params.get("textDocument").and_then(|t| t.get_str("uri")).unwrap_or("");
        let Some(doc) = self.docs.get(uri) else { return Json::Arr(Vec::new()) };
        let Some(sema) = &doc.sema else { return Json::Arr(Vec::new()) };
        let mut hints = Vec::new();
        for h in &sema.inlay_hints {
            if same_path(&h.filename, &doc.path) {
                let u16_col = utf8_col_to_utf16(&doc.text, &doc.line_starts, h.line, h.column);
                hints.push(Json::obj([
                    (
                        "position",
                        Json::obj([
                            ("line", Json::Int(h.line.saturating_sub(1) as i64)),
                            ("character", Json::Int(u16_col as i64)),
                        ]),
                    ),
                    ("label", Json::Str(h.label.clone())),
                    ("kind", Json::Int(h.kind as i64)),
                ]));
            }
        }
        Json::Arr(hints)
    }

    fn handle_semantic_tokens(&self, params: &Json) -> Json {
        let uri = params.get("textDocument").and_then(|t| t.get_str("uri")).unwrap_or("");
        let Some(doc) = self.docs.get(uri) else { return Json::obj([("data", Json::Arr(Vec::new()))]) };
        let mut data = Vec::new();
        let mut prev_line = 0u32;
        let mut prev_start = 0u32;
        for t in &doc.tokens {
            if matches!(t.kind, TokenKind::EndOfFile | TokenKind::Invalid) {
                continue;
            }
            let tt = if t.kind.is_primitive_type() {
                1
            } else if t.kind.as_str().chars().next().map(|c| c.is_ascii_alphabetic()).unwrap_or(false)
                && t.kind != TokenKind::Ident
            {
                0
            } else {
                match t.kind {
                    TokenKind::StringLit | TokenKind::InterpStart | TokenKind::InterpMid | TokenKind::InterpEnd | TokenKind::CharLit => 4,
                    TokenKind::IntLit | TokenKind::FloatLit => 5,
                    TokenKind::Ident => 3,
                    _ => 6,
                }
            };
            let line0 = t.loc.line.saturating_sub(1);
            let start = utf8_col_to_utf16(&doc.text, &doc.line_starts, t.loc.line, t.loc.column);
            let len_u16 = t.lexeme.encode_utf16().count() as u32;
            let dl = line0.saturating_sub(prev_line);
            let ds = if dl == 0 { start.saturating_sub(prev_start) } else { start };
            data.push(Json::Int(dl as i64));
            data.push(Json::Int(ds as i64));
            data.push(Json::Int(len_u16 as i64));
            data.push(Json::Int(tt));
            data.push(Json::Int(0));
            prev_line = line0;
            prev_start = start;
        }
        Json::obj([("data", Json::Arr(data))])
    }

    fn handle_signature_help(&self, params: &Json) -> Json {
        let Some((doc, line, col)) = self.doc_and_pos(params) else { return Json::Null };
        let Some(tok) = doc
            .tokens
            .iter()
            .rev()
            .find(|t| t.kind == TokenKind::Ident && (t.loc.line < line || (t.loc.line == line && t.loc.column <= col)))
        else {
            return Json::Null;
        };
        if let Some(sema) = &doc.sema {
            if let Some(sig) = sema.funcs.get(&tok.lexeme) {
                return Json::obj([(
                    "signatures",
                    Json::Arr(vec![Json::obj([(
                        "label",
                        Json::Str(format!("seyal {} : {}", tok.lexeme, sig.func_type.display_name())),
                    )])]),
                )]);
            }
        }
        Json::Null
    }
}

fn builtin_hover_doc(word: &str) -> Option<&'static str> {
    Some(match word {
        "seyal" => "**seyal** — Function declaration (`seyal name(params) : ReturnType { ... }`)",
        "vagai" => "**vagai** — User type declaration (`kattamaippu` struct, `pattiyal` enum/union, `vaguppu` class)",
        "edu" => "**edu** — Immutable variable binding (use `edu maari` for mutable bindings)",
        "maradha" => "**maradha** — Compile-time constant declaration",
        "format" => "**format!(fmt, args...)** — Format arguments into a new heap `sorgal` string",
        "type_name" => "**type_name!(T)** — Returns the compile-time name string of type or expression `T`",
        "field_count" => "**field_count!(T)** — Returns the compile-time field count of struct/class `T`",
        "urudhi" => "**urudhi!(cond)** — Runtime assertion panic if `cond` evaluates to `illai`",
        "achidu" | "achiduVari" => "**achiduVari(args...)** — Print formatted values to standard output",
        "mudivil" => "**mudivil** — Deferred cleanup statement executed on scope exit (`mudivil?` on error exit only)",
        _ => return None,
    })
}

fn make_response(id: Option<Json>, result: Json) -> Json {
    Json::obj([
        ("jsonrpc", Json::Str("2.0".into())),
        ("id", id.unwrap_or(Json::Null)),
        ("result", result),
    ])
}

fn make_hover(md: &str) -> Json {
    Json::obj([(
        "contents",
        Json::obj([
            ("kind", Json::Str("markdown".into())),
            ("value", Json::Str(md.to_string())),
        ]),
    )])
}

fn make_lsp_diag(line0: u32, col0: u32, len: u32, severity: i64, msg: &str) -> Json {
    Json::obj([
        (
            "range",
            Json::obj([
                ("start", Json::obj([("line", Json::Int(line0 as i64)), ("character", Json::Int(col0 as i64))])),
                (
                    "end",
                    Json::obj([
                        ("line", Json::Int(line0 as i64)),
                        ("character", Json::Int((col0 + len) as i64)),
                    ]),
                ),
            ]),
        ),
        ("severity", Json::Int(severity)),
        ("source", Json::Str("iyal-lsp".into())),
        ("message", Json::Str(msg.to_string())),
    ])
}

fn compute_line_starts(text: &str) -> Vec<usize> {
    let mut starts = vec![0usize];
    for (i, b) in text.bytes().enumerate() {
        if b == b'\n' {
            starts.push(i + 1);
        }
    }
    starts
}

fn utf8_col_to_utf16(text: &str, line_starts: &[usize], line1: u32, col1: u32) -> u32 {
    let idx = line1.saturating_sub(1) as usize;
    let Some(&ls) = line_starts.get(idx) else { return col1.saturating_sub(1) };
    let target_off = (ls + col1.saturating_sub(1) as usize).min(text.len());
    text.get(ls..target_off)
        .map(|s| s.encode_utf16().count() as u32)
        .unwrap_or(col1.saturating_sub(1))
}

fn utf16_col_to_utf8(text: &str, line_starts: &[usize], line1: u32, u16_col0: u32) -> u32 {
    let idx = line1.saturating_sub(1) as usize;
    let Some(&ls) = line_starts.get(idx) else { return u16_col0 + 1 };
    let slice = &text[ls..];
    let mut seen_u16 = 0u32;
    let mut utf8_bytes = 0u32;
    for ch in slice.chars() {
        if ch == '\n' || seen_u16 >= u16_col0 {
            break;
        }
        seen_u16 += ch.len_utf16() as u32;
        utf8_bytes += ch.len_utf8() as u32;
    }
    utf8_bytes + 1
}

fn uri_to_path(uri: &str) -> String {
    if let Some(rest) = uri.strip_prefix("file:///") {
        let decoded = rest.replace("%3A", ":").replace("%20", " ");
        if cfg!(windows) {
            return decoded;
        }
        return format!("/{}", decoded);
    }
    uri.to_string()
}

fn path_to_uri(path: &str) -> String {
    let norm = path.replace('\\', "/");
    if norm.starts_with('/') {
        format!("file://{}", norm)
    } else {
        format!("file:///{}", norm)
    }
}

fn same_path(a: &str, b: &str) -> bool {
    a.replace('\\', "/").eq_ignore_ascii_case(&b.replace('\\', "/"))
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn lsp_lifecycle_hover_inlay_format_diagnostics() {
        let mut srv = LspServer::new();
        let init_resp = srv.handle_message(&parse_json(r#"{"jsonrpc":"2.0","id":1,"method":"initialize","params":{}}"#).unwrap());
        assert_eq!(init_resp.len(), 1);
        assert!(init_resp[0].encode().contains("semanticTokensProvider"));

        let diags = srv.handle_message(&Json::obj([
            ("jsonrpc", Json::Str("2.0".into())),
            ("method", Json::Str("textDocument/didOpen".into())),
            (
                "params",
                Json::obj([(
                    "textDocument",
                    Json::obj([
                        ("uri", Json::Str("file:///test.iyal".into())),
                        ("text", Json::Str("seyal thodakkam() : en64 {\n  edu x := 10;\n  thiruppu x;\n}\n".into())),
                    ]),
                )]),
            ),
        ]));
        assert_eq!(diags.len(), 1);

        let hints = srv.handle_message(&parse_json(r#"{"jsonrpc":"2.0","id":2,"method":"textDocument/inlayHint","params":{"textDocument":{"uri":"file:///test.iyal"}}}"#).unwrap());
        assert!(hints[0].encode().contains("en64"));

        let hover = srv.handle_message(&parse_json(r#"{"jsonrpc":"2.0","id":3,"method":"textDocument/hover","params":{"textDocument":{"uri":"file:///test.iyal"},"position":{"line":0,"character":7}}}"#).unwrap());
        assert!(hover[0].encode().contains("thodakkam"));

        let sem = srv.handle_message(&parse_json(r#"{"jsonrpc":"2.0","id":4,"method":"textDocument/semanticTokens/full","params":{"textDocument":{"uri":"file:///test.iyal"}}}"#).unwrap());
        assert!(sem[0].encode().contains("data"));
    }
}
