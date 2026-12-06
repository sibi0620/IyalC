use zed_extension_api::{self as zed, settings::LspSettings, LanguageServerId, Result, Worktree};

struct IyalExtension;

impl IyalExtension {
    const LANGUAGE_SERVER_ID: &'static str = "iyal-lsp";
}

impl zed::Extension for IyalExtension {
    fn new() -> Self {
        Self
    }

    fn language_server_command(
        &mut self,
        language_server_id: &LanguageServerId,
        worktree: &Worktree,
    ) -> Result<zed::Command> {
        if language_server_id.as_ref() != Self::LANGUAGE_SERVER_ID {
            return Err(format!("Unknown language server: {}", language_server_id.as_ref()));
        }

        let lsp_settings = LspSettings::for_worktree(language_server_id.as_ref(), worktree).ok();

        if let Some(binary) = lsp_settings.as_ref().and_then(|s| s.binary.as_ref()) {
            if let Some(path) = binary.path.clone() {
                let args = binary.arguments.clone().unwrap_or_default();
                let env = binary
                    .env
                    .clone()
                    .map(|map| map.into_iter().collect())
                    .unwrap_or_default();
                return Ok(zed::Command {
                    command: path,
                    args,
                    env,
                });
            }
        }

        if let Some(path) = worktree.which("iyal-lsp") {
            return Ok(zed::Command {
                command: path,
                args: Vec::new(),
                env: Default::default(),
            });
        }

        let root = worktree.root_path();
        let candidates = [
            format!("{root}/build/iyal-lsp.exe"),
            format!("{root}/build/iyal-lsp"),
            format!("{root}/bin/iyal-lsp.exe"),
            format!("{root}/bin/iyal-lsp"),
        ];
        for candidate in candidates {
            if std::fs::metadata(&candidate).is_ok() {
                return Ok(zed::Command {
                    command: candidate,
                    args: Vec::new(),
                    env: Default::default(),
                });
            }
        }

        Err(
            "iyal-lsp binary not found in PATH or build/. Configure lsp.iyal-lsp.binary.path in Zed settings."
                .to_string(),
        )
    }
}

zed::register_extension!(IyalExtension);
