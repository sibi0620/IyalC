#[derive(Clone, Debug, PartialEq, Eq)]
pub struct SourceLocation {
    pub filename: String,
    pub line: u32,
    pub column: u32,
    pub offset: usize,
    pub length: usize,
}

impl Default for SourceLocation {
    fn default() -> Self {
        Self {
            filename: "<input>".to_string(),
            line: 1,
            column: 1,
            offset: 0,
            length: 1,
        }
    }
}

#[derive(Copy, Clone, Debug, PartialEq, Eq, Hash)]
pub enum TokenKind {
    EndOfFile,
    Invalid,

    // Identifiers and literals
    Ident,
    IntLit,
    FloatLit,
    CharLit,
    StringLit,
    InterpStart,
    InterpMid,
    InterpEnd,

    // Exact Tanglish keywords (59)
    KwSeyal,
    KwThodakkam,
    KwEn8,
    KwEn16,
    KwEn32,
    KwEn64,
    KwUen8,
    KwUen16,
    KwUen32,
    KwUen64,
    KwThasam32,
    KwThasam64,
    KwEzhuthu,
    KwSorgal,
    KwAlavu,
    KwUalavu,
    KwBoolium,
    KwAam,
    KwIllai,
    KwEdu,
    KwMaradha,
    KwMaari,
    KwPattiyal,
    KwKattamaippu,
    KwOvvoru,
    KwOvvondraga,
    KwVarai,
    KwThodaru,
    KwNiruthu,
    KwPoruthu,
    KwNilai,
    KwMatravai,
    KwVaguppu,
    KwPothu,
    KwThani,
    KwUruvakku,
    KwSuya,
    KwEnil,
    KwAllathu,
    KwIllayanil,
    KwSei,
    KwVagai,
    KwThiruppu,
    KwInmai,
    KwVeliyil,
    KwUl,
    KwAaga,
    KwVerumai,
    KwThoguppu,
    KwSerku,
    KwMudivil,
    KwAlavuOf,
    KwAzhi,
    KwOppu,
    KwSothanai,
    KwVirivu,
    KwV4f32,
    KwV4f64,
    KwV4i32,

    // Punctuation & delimiters
    LParen,
    RParen,
    LBrace,
    RBrace,
    LBracket,
    RBracket,
    Colon,
    ColonEq,
    Semicolon,
    Comma,
    Dot,
    DotDot,
    Ellipsis,
    At,
    Caret,
    Dollar,
    Question,
    QuestionQuestion,

    // Operators
    Eq,
    PlusEq,
    MinusEq,
    StarEq,
    SlashEq,
    PercentEq,
    FatArrow,
    EqEq,
    Bang,
    BangEq,
    Lt,
    LtEq,
    Shl,
    Gt,
    GtEq,
    Shr,
    Plus,
    Minus,
    Star,
    Slash,
    Percent,
    Tilde,
    Amp,
    AmpAmp,
    Pipe,
    PipePipe,
    PipeGt,
}

impl TokenKind {
    pub fn as_str(&self) -> &'static str {
        match self {
            TokenKind::EndOfFile => "EOF",
            TokenKind::Invalid => "INVALID",
            TokenKind::Ident => "IDENT",
            TokenKind::IntLit => "INT_LIT",
            TokenKind::FloatLit => "FLOAT_LIT",
            TokenKind::CharLit => "CHAR_LIT",
            TokenKind::StringLit => "STRING_LIT",
            TokenKind::InterpStart => "INTERP_START",
            TokenKind::InterpMid => "INTERP_MID",
            TokenKind::InterpEnd => "INTERP_END",
            TokenKind::KwSeyal => "seyal",
            TokenKind::KwThodakkam => "thodakkam",
            TokenKind::KwEn8 => "en8",
            TokenKind::KwEn16 => "en16",
            TokenKind::KwEn32 => "en32",
            TokenKind::KwEn64 => "en64",
            TokenKind::KwUen8 => "u_en8",
            TokenKind::KwUen16 => "u_en16",
            TokenKind::KwUen32 => "u_en32",
            TokenKind::KwUen64 => "u_en64",
            TokenKind::KwThasam32 => "thasam32",
            TokenKind::KwThasam64 => "thasam64",
            TokenKind::KwEzhuthu => "ezhuthu",
            TokenKind::KwSorgal => "sorgal",
            TokenKind::KwAlavu => "alavu",
            TokenKind::KwUalavu => "u_alavu",
            TokenKind::KwBoolium => "boolium",
            TokenKind::KwAam => "aam",
            TokenKind::KwIllai => "illai",
            TokenKind::KwEdu => "edu",
            TokenKind::KwMaradha => "maradha",
            TokenKind::KwMaari => "maari",
            TokenKind::KwPattiyal => "pattiyal",
            TokenKind::KwKattamaippu => "kattamaippu",
            TokenKind::KwOvvoru => "ovvoru",
            TokenKind::KwOvvondraga => "ovvondraga",
            TokenKind::KwVarai => "varai",
            TokenKind::KwThodaru => "thodaru",
            TokenKind::KwNiruthu => "niruthu",
            TokenKind::KwPoruthu => "poruthu",
            TokenKind::KwNilai => "nilai",
            TokenKind::KwMatravai => "matravai",
            TokenKind::KwVaguppu => "vaguppu",
            TokenKind::KwPothu => "pothu",
            TokenKind::KwThani => "thani",
            TokenKind::KwUruvakku => "uruvakku",
            TokenKind::KwSuya => "suya",
            TokenKind::KwEnil => "enil",
            TokenKind::KwAllathu => "allathu",
            TokenKind::KwIllayanil => "illayanil",
            TokenKind::KwSei => "sei",
            TokenKind::KwVagai => "vagai",
            TokenKind::KwThiruppu => "thiruppu",
            TokenKind::KwInmai => "inmai",
            TokenKind::KwVeliyil => "veliyil",
            TokenKind::KwUl => "ul",
            TokenKind::KwAaga => "aaga",
            TokenKind::KwVerumai => "verumai",
            TokenKind::KwThoguppu => "thoguppu",
            TokenKind::KwSerku => "serku",
            TokenKind::KwMudivil => "mudivil",
            TokenKind::KwAlavuOf => "alavu_of",
            TokenKind::KwAzhi => "azhi",
            TokenKind::KwOppu => "oppu",
            TokenKind::KwSothanai => "sothanai",
            TokenKind::KwVirivu => "virivu",
            TokenKind::KwV4f32 => "v4f32",
            TokenKind::KwV4f64 => "v4f64",
            TokenKind::KwV4i32 => "v4i32",
            TokenKind::LParen => "(",
            TokenKind::RParen => ")",
            TokenKind::LBrace => "{",
            TokenKind::RBrace => "}",
            TokenKind::LBracket => "[",
            TokenKind::RBracket => "]",
            TokenKind::Colon => ":",
            TokenKind::ColonEq => ":=",
            TokenKind::Semicolon => ";",
            TokenKind::Comma => ",",
            TokenKind::Dot => ".",
            TokenKind::DotDot => "..",
            TokenKind::Ellipsis => "...",
            TokenKind::At => "@",
            TokenKind::Caret => "^",
            TokenKind::Dollar => "$",
            TokenKind::Question => "?",
            TokenKind::QuestionQuestion => "??",
            TokenKind::Eq => "=",
            TokenKind::PlusEq => "+=",
            TokenKind::MinusEq => "-=",
            TokenKind::StarEq => "*=",
            TokenKind::SlashEq => "/=",
            TokenKind::PercentEq => "%=",
            TokenKind::FatArrow => "=>",
            TokenKind::EqEq => "==",
            TokenKind::Bang => "!",
            TokenKind::BangEq => "!=",
            TokenKind::Lt => "<",
            TokenKind::LtEq => "<=",
            TokenKind::Shl => "<<",
            TokenKind::Gt => ">",
            TokenKind::GtEq => ">=",
            TokenKind::Shr => ">>",
            TokenKind::Plus => "+",
            TokenKind::Minus => "-",
            TokenKind::Star => "*",
            TokenKind::Slash => "/",
            TokenKind::Percent => "%",
            TokenKind::Tilde => "~",
            TokenKind::Amp => "&",
            TokenKind::AmpAmp => "&&",
            TokenKind::Pipe => "|",
            TokenKind::PipePipe => "||",
            TokenKind::PipeGt => "|>",
        }
    }

    pub fn is_primitive_type(&self) -> bool {
        matches!(
            self,
            TokenKind::KwEn8
                | TokenKind::KwEn16
                | TokenKind::KwEn32
                | TokenKind::KwEn64
                | TokenKind::KwUen8
                | TokenKind::KwUen16
                | TokenKind::KwUen32
                | TokenKind::KwUen64
                | TokenKind::KwThasam32
                | TokenKind::KwThasam64
                | TokenKind::KwEzhuthu
                | TokenKind::KwSorgal
                | TokenKind::KwAlavu
                | TokenKind::KwUalavu
                | TokenKind::KwBoolium
                | TokenKind::KwInmai
                | TokenKind::KwV4f32
                | TokenKind::KwV4f64
                | TokenKind::KwV4i32
        )
    }
}

#[derive(Clone, Debug)]
pub struct Token {
    pub kind: TokenKind,
    pub lexeme: String,
    pub loc: SourceLocation,
    pub int_val: u64,
    pub float_val: f64,
    pub char_val: char,
    pub str_val: String,
    pub suffix_kind: TokenKind,
}

impl Default for Token {
    fn default() -> Self {
        Self {
            kind: TokenKind::Invalid,
            lexeme: String::new(),
            loc: SourceLocation::default(),
            int_val: 0,
            float_val: 0.0,
            char_val: '\0',
            str_val: String::new(),
            suffix_kind: TokenKind::EndOfFile,
        }
    }
}
