use iyal_ast::SourceLocation;
use std::collections::HashMap;
use std::io::Write;

#[derive(Clone, Debug)]
pub struct Diagnostic {
    pub is_warning: bool,
    pub loc: SourceLocation,
    pub message: String,
    pub hint: String,
}

#[derive(Clone, Debug, Default)]
pub struct DiagnosticEngine {
    sources: HashMap<String, String>,
    diagnostics: Vec<Diagnostic>,
    error_count: usize,
    warning_count: usize,
}

impl DiagnosticEngine {
    pub fn new(main_file: &str, main_source: &str) -> Self {
        let mut eng = Self::default();
        eng.register_source(main_file, main_source);
        eng
    }

    pub fn register_source(&mut self, filename: &str, source: &str) {
        self.sources.insert(filename.to_string(), source.to_string());
    }

    pub fn report_error(&mut self, loc: SourceLocation, message: impl Into<String>, hint: impl Into<String>) {
        self.error_count += 1;
        self.diagnostics.push(Diagnostic {
            is_warning: false,
            loc,
            message: message.into(),
            hint: hint.into(),
        });
    }

    pub fn report_warning(&mut self, loc: SourceLocation, message: impl Into<String>, hint: impl Into<String>) {
        self.warning_count += 1;
        self.diagnostics.push(Diagnostic {
            is_warning: true,
            loc,
            message: message.into(),
            hint: hint.into(),
        });
    }

    pub fn has_errors(&self) -> bool {
        self.error_count > 0
    }

    pub fn diagnostics(&self) -> &[Diagnostic] {
        &self.diagnostics
    }

    pub fn print_all<W: Write>(&self, out: &mut W) {
        for d in &self.diagnostics {
            let label = if d.is_warning {
                "echcharikkai (warning)"
            } else {
                "pizhai (error)"
            };
            let _ = writeln!(out, "{}:{}:{}: {}: {}", d.loc.filename, d.loc.line, d.loc.column, label, d.message);
            if let Some(src) = self.sources.get(&d.loc.filename) {
                if d.loc.line > 0 {
                    if let Some(line_str) = src.lines().nth((d.loc.line - 1) as usize) {
                        let line_clean = line_str.trim_end_matches('\r');
                        let lnum = d.loc.line.to_string();
                        let pad = " ".repeat(lnum.len());
                        let _ = writeln!(out, " {} |", pad);
                        let _ = writeln!(out, " {} | {}", lnum, line_clean);
                        let col_off = d.loc.column.saturating_sub(1) as usize;
                        let carets = "^".repeat(d.loc.length.max(1));
                        let _ = writeln!(out, " {} | {}{}", pad, " ".repeat(col_off), carets);
                    }
                }
            }
            if !d.hint.is_empty() {
                let _ = writeln!(out, "   parindhurai (fix): {}", d.hint);
            }
        }
    }
}
