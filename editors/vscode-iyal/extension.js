'use strict';

const cp = require('child_process');
const fs = require('fs');
const os = require('os');
const path = require('path');
const vscode = require('vscode');

const IS_WIN = process.platform === 'win32';

function withExe(name) {
  if (!IS_WIN) return name;
  return name.toLowerCase().endsWith('.exe') ? name : name + '.exe';
}

function isExecutableFile(p) {
  try {
    return Boolean(p) && fs.existsSync(p) && fs.statSync(p).isFile();
  } catch {
    return false;
  }
}

function findOnPath(cmdName) {
  const pathEnv = process.env.PATH || '';
  const parts = pathEnv.split(path.delimiter).filter(Boolean);
  const candidateName = withExe(cmdName);
  for (const dir of parts) {
    const full = path.join(dir, candidateName);
    if (isExecutableFile(full)) return full;
    if (IS_WIN) {
      const bare = path.join(dir, cmdName);
      if (isExecutableFile(bare)) return bare;
    }
  }
  return null;
}

function resolveToolBinary(settingKey, defaultName, docPath) {
  const cfgVal = (vscode.workspace.getConfiguration('iyal').get(settingKey) || '').trim();
  if (cfgVal && cfgVal !== defaultName) {
    if (isExecutableFile(cfgVal)) return cfgVal;
    const onPath = findOnPath(cfgVal);
    if (onPath) return onPath;
  }

  const exeName = withExe(defaultName);
  const roots = [];
  if (vscode.workspace.workspaceFolders) {
    for (const wf of vscode.workspace.workspaceFolders) {
      roots.push(wf.uri.fsPath);
    }
  }
  if (docPath) {
    let cur = path.dirname(docPath);
    for (let i = 0; i < 6 && cur; i++) {
      roots.push(cur);
      const parent = path.dirname(cur);
      if (parent === cur) break;
      cur = parent;
    }
  }

  const relCandidates = [
    path.join('build', exeName),
    path.join('build', 'Release', exeName),
    path.join('build', 'Debug', exeName),
    path.join('dist', 'bin', exeName),
    path.join('dist', exeName),
    exeName,
  ];
  for (const r of roots) {
    for (const rel of relCandidates) {
      const full = path.join(r, rel);
      if (isExecutableFile(full)) return full;
    }
  }

  return findOnPath(defaultName);
}

function mapCompletionKind(lspKind) {
  switch (lspKind) {
    case 2: return vscode.CompletionItemKind.Method;
    case 3: return vscode.CompletionItemKind.Function;
    case 5: return vscode.CompletionItemKind.Field;
    case 6: return vscode.CompletionItemKind.Variable;
    case 7: return vscode.CompletionItemKind.Class;
    case 8: return vscode.CompletionItemKind.Interface;
    case 9: return vscode.CompletionItemKind.Module;
    case 13: return vscode.CompletionItemKind.Enum;
    case 14: return vscode.CompletionItemKind.Keyword;
    case 20: return vscode.CompletionItemKind.EnumMember;
    case 21: return vscode.CompletionItemKind.Constant;
    case 22: return vscode.CompletionItemKind.Struct;
    default: return vscode.CompletionItemKind.Text;
  }
}

function mapSymbolKind(lspKind) {
  switch (lspKind) {
    case 2: return vscode.SymbolKind.Module;
    case 3: return vscode.SymbolKind.Namespace;
    case 5: return vscode.SymbolKind.Class;
    case 6: return vscode.SymbolKind.Method;
    case 8: return vscode.SymbolKind.Field;
    case 9: return vscode.SymbolKind.Constructor;
    case 10: return vscode.SymbolKind.Enum;
    case 11: return vscode.SymbolKind.Interface;
    case 12: return vscode.SymbolKind.Function;
    case 13: return vscode.SymbolKind.Variable;
    case 14: return vscode.SymbolKind.Constant;
    case 22: return vscode.SymbolKind.EnumMember;
    case 23: return vscode.SymbolKind.Struct;
    case 26: return vscode.SymbolKind.TypeParameter;
    default: return vscode.SymbolKind.Variable;
  }
}

class IyalLspClient {
  constructor(output, diagnostics) {
    this.output = output;
    this.diagnostics = diagnostics;
    this.proc = null;
    this.rxBuf = Buffer.alloc(0);
    this.nextId = 1;
    this.pending = new Map();
    this.readyPromise = null;
    this.syncedVersions = new Map();
    this.cwd = undefined;
  }

  async ensureStarted(docPath) {
    if (this.proc && !this.proc.killed && this.readyPromise) {
      return this.readyPromise;
    }
    const bin = resolveToolBinary('lsp.path', 'iyal-lsp', docPath);
    if (!bin) {
      this.output.appendLine('[iyal] iyal-lsp executable not found. Configure "iyal.lsp.path" or build the compiler in build/.');
      return false;
    }

    const cwd = (vscode.workspace.workspaceFolders && vscode.workspace.workspaceFolders[0])
      ? vscode.workspace.workspaceFolders[0].uri.fsPath
      : (docPath ? path.dirname(docPath) : undefined);

    this.output.appendLine(`[iyal] Starting LSP: ${bin} (cwd=${cwd || ''})`);
    this.cwd = cwd;
    this.rxBuf = Buffer.alloc(0);
    this.syncedVersions.clear();

    const proc = cp.spawn(bin, [], { cwd, stdio: ['pipe', 'pipe', 'pipe'] });
    this.proc = proc;

    proc.stdout.on('data', (chunk) => this._onStdout(chunk));
    proc.stderr.on('data', (chunk) => {
      const msg = chunk.toString('utf8').trim();
      if (msg) this.output.appendLine(`[iyal-lsp stderr] ${msg}`);
    });
    proc.on('exit', (code) => {
      this.output.appendLine(`[iyal] iyal-lsp exited with code ${code}`);
      for (const [, entry] of this.pending) {
        entry.resolve(null);
      }
      this.pending.clear();
      if (this.proc === proc) {
        this.proc = null;
        this.readyPromise = null;
      }
    });

    this.readyPromise = (async () => {
      const rootUri = cwd ? vscode.Uri.file(cwd).toString() : null;
      const res = await this.sendRequest('initialize', {
        processId: process.pid,
        rootUri,
        capabilities: {
          textDocument: {
            hover: { contentFormat: ['markdown', 'plaintext'] },
            completion: { completionItem: { snippetSupport: false } },
          },
        },
      });
      if (res) {
        this.sendNotification('initialized', {});
        return true;
      }
      return false;
    })();

    return this.readyPromise;
  }

  _onStdout(chunk) {
    this.rxBuf = Buffer.concat([this.rxBuf, chunk]);
    while (true) {
      const sepIdx = this.rxBuf.indexOf('\r\n\r\n');
      if (sepIdx === -1) break;
      const header = this.rxBuf.slice(0, sepIdx).toString('ascii');
      const match = /Content-Length:\s*(\d+)/i.exec(header);
      if (!match) {
        this.rxBuf = this.rxBuf.slice(sepIdx + 4);
        continue;
      }
      const len = parseInt(match[1], 10);
      const total = sepIdx + 4 + len;
      if (this.rxBuf.length < total) break;
      const bodyStr = this.rxBuf.slice(sepIdx + 4, total).toString('utf8');
      this.rxBuf = this.rxBuf.slice(total);
      try {
        this._handleMessage(JSON.parse(bodyStr));
      } catch (err) {
        this.output.appendLine(`[iyal] Invalid JSON from LSP: ${err.message}`);
      }
    }
  }

  _handleMessage(msg) {
    if (msg.id !== undefined && this.pending.has(msg.id)) {
      const entry = this.pending.get(msg.id);
      this.pending.delete(msg.id);
      clearTimeout(entry.timer);
      entry.resolve(msg.result !== undefined ? msg.result : null);
      return;
    }
    if (msg.method === 'textDocument/publishDiagnostics' && msg.params) {
      const uri = vscode.Uri.parse(msg.params.uri);
      const list = (msg.params.diagnostics || []).map((d) => {
        const r = d.range || { start: { line: 0, character: 0 }, end: { line: 0, character: 1 } };
        const range = new vscode.Range(
          new vscode.Position(r.start.line || 0, r.start.character || 0),
          new vscode.Position(r.end.line || 0, r.end.character || 0)
        );
        const sev = d.severity === 2
          ? vscode.DiagnosticSeverity.Warning
          : vscode.DiagnosticSeverity.Error;
        const diag = new vscode.Diagnostic(range, d.message || '', sev);
        diag.source = d.source || 'iyalc';
        return diag;
      });
      this.diagnostics.set(uri, list);
    }
  }

  _writeFrame(obj) {
    if (!this.proc || !this.proc.stdin || this.proc.stdin.destroyed) return false;
    const payload = Buffer.from(JSON.stringify(obj), 'utf8');
    const header = Buffer.from(`Content-Length: ${payload.length}\r\n\r\n`, 'ascii');
    this.proc.stdin.write(Buffer.concat([header, payload]));
    return true;
  }

  sendNotification(method, params) {
    this._writeFrame({ jsonrpc: '2.0', method, params });
  }

  sendRequest(method, params, timeoutMs = 4000) {
    const id = this.nextId++;
    return new Promise((resolve) => {
      const timer = setTimeout(() => {
        if (this.pending.has(id)) {
          this.pending.delete(id);
          resolve(null);
        }
      }, timeoutMs);
      this.pending.set(id, { resolve, timer });
      if (!this._writeFrame({ jsonrpc: '2.0', id, method, params })) {
        clearTimeout(timer);
        this.pending.delete(id);
        resolve(null);
      }
    });
  }

  async syncDocument(doc) {
    if (!doc || doc.languageId !== 'iyal') return false;
    const ok = await this.ensureStarted(doc.uri.fsPath);
    if (!ok) return false;
    const uriStr = doc.uri.toString();
    const sentVer = this.syncedVersions.get(uriStr);
    if (sentVer === undefined) {
      this.syncedVersions.set(uriStr, doc.version);
      this.sendNotification('textDocument/didOpen', {
        textDocument: {
          uri: uriStr,
          languageId: doc.languageId,
          version: doc.version,
          text: doc.getText(),
        },
      });
    } else if (sentVer !== doc.version) {
      this.syncedVersions.set(uriStr, doc.version);
      this.sendNotification('textDocument/didChange', {
        textDocument: { uri: uriStr, version: doc.version },
        contentChanges: [{ text: doc.getText() }],
      });
    }
    return true;
  }

  closeDocument(doc) {
    const uriStr = doc.uri.toString();
    if (this.syncedVersions.has(uriStr)) {
      this.syncedVersions.delete(uriStr);
      this.diagnostics.delete(doc.uri);
      this.sendNotification('textDocument/didClose', { textDocument: { uri: uriStr } });
    }
  }

  async stop() {
    if (!this.proc) return;
    try {
      await this.sendRequest('shutdown', null, 500);
      this.sendNotification('exit', null);
    } catch {
      // Ignore shutdown error
    }
    try {
      this.proc.kill();
    } catch {
      // Already exited
    }
    this.proc = null;
    this.readyPromise = null;
  }
}

function classifyIyalHeadText(head) {
  let i = 0;
  const n = head.length;
  const skipWsAndComments = () => {
    while (i < n) {
      const c = head[i];
      if (c === ' ' || c === '\t' || c === '\r' || c === '\n') {
        i++;
      } else if (c === '/' && head[i + 1] === '/') {
        i += 2;
        while (i < n && head[i] !== '\n') i++;
      } else if (c === '/' && head[i + 1] === '*') {
        i += 2;
        while (i < n && !(head[i] === '*' && head[i + 1] === '/')) i++;
        if (i < n) i += 2;
      } else {
        break;
      }
    }
  };
  const readWord = () => {
    skipWsAndComments();
    const start = i;
    while (i < n && /[a-zA-Z0-9_]/.test(head[i])) i++;
    return head.slice(start, i);
  };
  const w1 = readWord();
  if (w1 === 'thoguppu') {
    const modName = readWord();
    return modName ? { kind: 'module', name: modName } : null;
  }
  if (w1 === 'veliyil') {
    skipWsAndComments();
    if (head[i] === '"') {
      i++;
      while (i < n && head[i] !== '"' && head[i] !== '\n') i++;
      if (head[i] === '"') i++;
    }
    if (readWord() === 'thoguppu') {
      const modName = readWord();
      return modName ? { kind: 'ffi', name: modName } : null;
    }
  }
  return null;
}

function classifyIyalUri(uri) {
  if (!uri || uri.scheme !== 'file' || !uri.fsPath || !uri.fsPath.toLowerCase().endsWith('.iyal')) {
    return null;
  }
  const openDoc = vscode.workspace.textDocuments.find((d) => d.uri.toString() === uri.toString());
  if (openDoc) {
    const head = openDoc.getText(new vscode.Range(0, 0, Math.min(40, openDoc.lineCount), 0));
    return classifyIyalHeadText(head);
  }
  try {
    const fd = fs.openSync(uri.fsPath, 'r');
    try {
      const buf = Buffer.alloc(2048);
      const bytesRead = fs.readSync(fd, buf, 0, buf.length, 0);
      return classifyIyalHeadText(buf.slice(0, bytesRead).toString('utf8'));
    } finally {
      fs.closeSync(fd);
    }
  } catch {
    return null;
  }
}

function activate(context) {
  const output = vscode.window.createOutputChannel('Iyal Language Server');
  const diagnostics = vscode.languages.createDiagnosticCollection('iyal');
  const client = new IyalLspClient(output, diagnostics);
  const selector = [{ language: 'iyal' }];
  const decoEmitter = new vscode.EventEmitter();

  const decoProvider = vscode.window.registerFileDecorationProvider({
    onDidChangeFileDecorations: decoEmitter.event,
    provideFileDecoration(uri) {
      const info = classifyIyalUri(uri);
      if (!info) return undefined;
      if (info.kind === 'ffi') {
        return new vscode.FileDecoration(
          'FF',
          `Iyal FFI Module (${info.name})`,
          new vscode.ThemeColor('charts.blue')
        );
      }
      return new vscode.FileDecoration(
        'M',
        `Iyal Module (${info.name})`,
        new vscode.ThemeColor('charts.green')
      );
    },
  });

  const changeTimers = new Map();
  const scheduleSync = (doc) => {
    if (!doc || doc.languageId !== 'iyal') return;
    decoEmitter.fire(doc.uri);
    const key = doc.uri.toString();
    if (changeTimers.has(key)) clearTimeout(changeTimers.get(key));
    changeTimers.set(key, setTimeout(() => {
      changeTimers.delete(key);
      client.syncDocument(doc);
    }, 60));
  };

  for (const doc of vscode.workspace.textDocuments) {
    client.syncDocument(doc);
  }

  context.subscriptions.push(
    output,
    diagnostics,
    decoEmitter,
    decoProvider,
    vscode.workspace.onDidOpenTextDocument((doc) => {
      if (doc.languageId === 'iyal') decoEmitter.fire(doc.uri);
      client.syncDocument(doc);
    }),
    vscode.workspace.onDidSaveTextDocument((doc) => {
      if (doc.languageId === 'iyal') decoEmitter.fire(doc.uri);
    }),
    vscode.workspace.onDidChangeTextDocument((ev) => scheduleSync(ev.document)),
    vscode.workspace.onDidCloseTextDocument((doc) => client.closeDocument(doc)),

    vscode.languages.registerHoverProvider(selector, {
      async provideHover(doc, position) {
        if (!(await client.syncDocument(doc))) return null;
        const res = await client.sendRequest('textDocument/hover', {
          textDocument: { uri: doc.uri.toString() },
          position: { line: position.line, character: position.character },
        });
        if (!res || !res.contents) return null;
        const raw = typeof res.contents === 'string'
          ? res.contents
          : (res.contents.value || '');
        if (!raw) return null;
        const md = new vscode.MarkdownString(raw);
        md.isTrusted = false;
        return new vscode.Hover(md);
      },
    }),

    vscode.languages.registerCompletionItemProvider(
      selector,
      {
        async provideCompletionItems(doc, position) {
          if (!(await client.syncDocument(doc))) return [];
          const res = await client.sendRequest('textDocument/completion', {
            textDocument: { uri: doc.uri.toString() },
            position: { line: position.line, character: position.character },
          });
          if (!Array.isArray(res)) return [];
          return res.map((item) => {
            const ci = new vscode.CompletionItem(item.label, mapCompletionKind(item.kind));
            if (item.detail) ci.detail = item.detail;
            return ci;
          });
        },
      },
      '.', ':', ' ', '{', ','
    ),

    vscode.languages.registerDefinitionProvider(selector, {
      async provideDefinition(doc, position) {
        if (!(await client.syncDocument(doc))) return null;
        const res = await client.sendRequest('textDocument/definition', {
          textDocument: { uri: doc.uri.toString() },
          position: { line: position.line, character: position.character },
        });
        if (!res || !res.uri || !res.range) return null;
        const r = res.range;
        return new vscode.Location(
          vscode.Uri.parse(res.uri),
          new vscode.Range(
            new vscode.Position(r.start.line || 0, r.start.character || 0),
            new vscode.Position(r.end.line || 0, r.end.character || 0)
          )
        );
      },
    }),

    vscode.languages.registerSignatureHelpProvider(
      selector,
      {
        async provideSignatureHelp(doc, position) {
          if (!(await client.syncDocument(doc))) return null;
          const res = await client.sendRequest('textDocument/signatureHelp', {
            textDocument: { uri: doc.uri.toString() },
            position: { line: position.line, character: position.character },
          });
          if (!res || !Array.isArray(res.signatures) || res.signatures.length === 0) return null;
          const help = new vscode.SignatureHelp();
          help.signatures = res.signatures.map((sig) => {
            const si = new vscode.SignatureInformation(sig.label);
            if (Array.isArray(sig.parameters)) {
              si.parameters = sig.parameters.map((p) => new vscode.ParameterInformation(p.label));
            }
            return si;
          });
          help.activeSignature = res.activeSignature || 0;
          help.activeParameter = res.activeParameter || 0;
          return help;
        },
      },
      '(', ','
    ),

    vscode.languages.registerDocumentSymbolProvider(selector, {
      async provideDocumentSymbols(doc) {
        if (!(await client.syncDocument(doc))) return [];
        const res = await client.sendRequest('textDocument/documentSymbol', {
          textDocument: { uri: doc.uri.toString() },
        });
        if (!Array.isArray(res)) return [];
        const toVsRange = (r) => new vscode.Range(
          new vscode.Position((r && r.start && r.start.line) || 0, (r && r.start && r.start.character) || 0),
          new vscode.Position((r && r.end && r.end.line) || 0, (r && r.end && r.end.character) || 0)
        );
        const convert = (s) => {
          const sym = new vscode.DocumentSymbol(
            s.name || '?',
            s.detail || '',
            mapSymbolKind(s.kind),
            toVsRange(s.range),
            toVsRange(s.selectionRange || s.range)
          );
          if (Array.isArray(s.children)) {
            sym.children = s.children.map(convert);
          }
          return sym;
        };
        return res.map(convert);
      },
    }),

    vscode.languages.registerDocumentFormattingEditProvider({ language: 'iyal' }, {
      provideDocumentFormattingEdits(doc) {
        const fmtBin = resolveToolBinary('fmt.path', 'iyal-fmt', doc.uri.fsPath);
        if (!fmtBin) return [];
        const tmpFile = path.join(os.tmpdir(), `iyal_vsc_fmt_${process.pid}_${Date.now()}.iyal`);
        try {
          fs.writeFileSync(tmpFile, doc.getText(), 'utf8');
          const formatted = cp.execFileSync(fmtBin, [tmpFile], { encoding: 'utf8', maxBuffer: 8 * 1024 * 1024 });
          const fullRange = new vscode.Range(
            doc.positionAt(0),
            doc.positionAt(doc.getText().length)
          );
          return [vscode.TextEdit.replace(fullRange, formatted)];
        } catch {
          return [];
        } finally {
          try { fs.unlinkSync(tmpFile); } catch {}
        }
      },
    }),

    { dispose() { client.stop(); } }
  );
}

function deactivate() {
  return undefined;
}

module.exports = { activate, deactivate };
