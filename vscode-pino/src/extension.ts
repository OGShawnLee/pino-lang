import * as vscode from "vscode";
import {
  LanguageClient,
  LanguageClientOptions,
  ServerOptions,
  TransportKind,
} from "vscode-languageclient/node";

let client: LanguageClient | undefined;
let missingBinaryWarned = false;

function getConfig() {
  const config = vscode.workspace.getConfiguration("pino.lsp");
  const enable = config.get<boolean>("enable", true);
  const path = config.get<string>("path", "pino").trim() || "pino";
  const args = config.get<string[]>("args", ["lsp"]);
  return { enable, path, args };
}

async function stopClient(): Promise<void> {
  if (!client) {
    return;
  }
  const active = client;
  client = undefined;
  try {
    await active.stop();
  } catch {
    // Ignore shutdown errors when stopping a failed or already-exited server.
  }
}

async function startClient(showMissingWarning = true): Promise<void> {
  await stopClient();

  const { enable, path, args } = getConfig();
  if (!enable) {
    return;
  }

  const serverOptions: ServerOptions = {
    command: path,
    args,
    transport: TransportKind.stdio,
  };

  const clientOptions: LanguageClientOptions = {
    documentSelector: [
      { scheme: "file", language: "pino" },
      { scheme: "untitled", language: "pino" },
    ],
    outputChannelName: "Pino Language Server",
  };

  const nextClient = new LanguageClient(
    "pino-lsp",
    "Pino Language Server",
    serverOptions,
    clientOptions
  );

  try {
    await nextClient.start();
    client = nextClient;
    missingBinaryWarned = false;
  } catch (err) {
    const message = err instanceof Error ? err.message : String(err);
    const isMissing =
      message.includes("ENOENT") ||
      (err as NodeJS.ErrnoException | undefined)?.code === "ENOENT";

    if (showMissingWarning && (!missingBinaryWarned || !isMissing)) {
      if (isMissing) {
        missingBinaryWarned = true;
        void vscode.window.showWarningMessage(
          `Could not find the Pino executable ("${path}"). Install pino on your PATH or set "pino.lsp.path" in VS Code settings.`
        );
      } else {
        void vscode.window.showWarningMessage(
          `Failed to start Pino Language Server ("${path} ${args.join(" ")}"): ${message}`
        );
      }
    }
  }
}

export function activate(context: vscode.ExtensionContext): void {
  const restartCommand = vscode.commands.registerCommand(
    "pino.restartServer",
    async () => {
      missingBinaryWarned = false;
      const { enable } = getConfig();
      if (!enable) {
        await stopClient();
        void vscode.window.showInformationMessage(
          'Pino Language Server is disabled. Set "pino.lsp.enable" to true to enable it.'
        );
        return;
      }
      await startClient(true);
      if (client) {
        void vscode.window.showInformationMessage(
          "Pino Language Server restarted."
        );
      }
    }
  );

  const configWatcher = vscode.workspace.onDidChangeConfiguration(
    async (event) => {
      if (event.affectsConfiguration("pino.lsp")) {
        missingBinaryWarned = false;
        await startClient(true);
      }
    }
  );

  context.subscriptions.push(restartCommand, configWatcher);

  void startClient(true);
}

export async function deactivate(): Promise<void> {
  await stopClient();
}
