use zed_extension_api::{self as zed, settings::LspSettings, LanguageServerId, Result};

struct PinoExtension;

impl zed::Extension for PinoExtension {
    fn new() -> Self {
        Self
    }

    fn language_server_command(
        &mut self,
        language_server_id: &LanguageServerId,
        worktree: &zed::Worktree,
    ) -> Result<zed::Command> {
        let lsp_settings = LspSettings::for_worktree(language_server_id.as_ref(), worktree)
            .ok()
            .and_then(|settings| settings.binary);

        let args = lsp_settings
            .as_ref()
            .and_then(|binary| binary.arguments.clone())
            .unwrap_or_else(|| vec!["lsp".to_string()]);

        let command = if let Some(path) = lsp_settings.and_then(|binary| binary.path) {
            path
        } else {
            worktree.which("pino").ok_or_else(|| {
                "Could not find `pino` on PATH. Install the Pino CLI or configure `lsp.pino-lsp.binary.path` in Zed settings.json."
                    .to_string()
            })?
        };

        Ok(zed::Command {
            command,
            args,
            env: worktree.shell_env(),
        })
    }
}

zed::register_extension!(PinoExtension);
