// The editor's side of `kiln run`: buttons, the app's log, mistakes under Problems.
const { execFile } = require('node:child_process');
const fs = require('node:fs');
const os = require('node:os');
const path = require('node:path');
const vscode = require('vscode');
const { Session, problems } = require('./session');

let session = null, app = null, device = '';
let output, state, chosen, mistakes;

function kiln() {
    const set = vscode.workspace.getConfiguration('kiln').get('path');
    if (set) return set.replace(/^~(?=\/)/, os.homedir());
    const found = (process.env.PATH ?? '').split(path.delimiter).map(d => path.join(d, 'kiln')).find(p => fs.existsSync(p));
    // Kiln's own folder has the program too.
    const own = (vscode.workspace.workspaceFolders ?? []).map(f => path.join(f.uri.fsPath, 'bin/kiln')).find(p => fs.existsSync(p));
    return found ?? own ?? 'kiln';
}

function ask(...args) {
    return new Promise((resolve, reject) => execFile(kiln(), ['--json', ...args], { maxBuffer: 1 << 26 }, (error, out) => {
        const events = out.split('\n').filter(l => l.startsWith('{')).map(l => JSON.parse(l));
        const said = events.find(e => e.event === 'error');
        if (error && (said || !events.length)) reject(new Error(said?.text ?? error.message)); else resolve(events);
    }));
}

// The app a file is in: the nearest folder above it with a kiln.toml.
function appOf(file) {
    for (let dir = path.dirname(file); ; dir = path.dirname(dir)) {
        if (fs.existsSync(path.join(dir, 'kiln.toml'))) return dir;
        if (dir === path.dirname(dir)) return null;
    }
}
async function findApp() {
    const open = vscode.window.activeTextEditor?.document.uri;
    const here = open?.scheme === 'file' && appOf(open.fsPath);
    if (here) return here;
    const all = (await vscode.workspace.findFiles('**/kiln.toml', '**/{build,node_modules}/**')).map(u => path.dirname(u.fsPath)).sort();
    if (all.length < 2) return all[0] ?? null;
    const items = all.map(dir => ({ label: path.basename(dir), description: vscode.workspace.asRelativePath(dir), dir }));
    return (await vscode.window.showQuickPick(items, { placeHolder: 'Which app?' }))?.dir;
}

async function pickDevice() {
    const [{ devices }] = await ask('devices');
    const items = devices.filter(d => d.usable).map(d => ({ label: d.name, description: d.id, id: d.id }));
    const pick = await vscode.window.showQuickPick(items, { placeHolder: 'Where should the app run?' });
    if (!pick) return false;
    device = pick.id;
    chosen.text = `$(device-mobile) ${pick.label}`;
    return true;
}

function show(text, detail) {
    state.text = `Kiln: ${text}`;
    state.tooltip = detail;
    state.show();
}
function running(on) { vscode.commands.executeCommand('setContext', 'kiln.running', on); }

function showMistakes(text) {
    const files = new Map();
    for (const p of problems(text)) {
        const file = path.resolve(app, p.file);
        const at = new vscode.Range(p.line - 1, p.column - 1, p.line - 1, p.column);
        const about = new vscode.Diagnostic(at, p.text, p.warning ? vscode.DiagnosticSeverity.Warning : vscode.DiagnosticSeverity.Error);
        about.source = 'kiln';
        files.set(file, [...(files.get(file) ?? []), about]);
    }
    mistakes.clear();
    for (const [file, list] of files) mistakes.set(vscode.Uri.file(file), list);
    return files.size;
}

async function run() {
    if (session) return;
    app = await findApp();
    if (!app) return void vscode.window.showErrorMessage('No Kiln app is open: Kiln: New App makes one.');
    if (!device && !await pickDevice()) return;
    await vscode.workspace.saveAll(false);
    output.clear();
    output.show(true);
    mistakes.clear();
    // Files DevTools opens come to this editor.
    const editor = { vscode: 'code', 'vscode-insiders': 'code-insiders', vscodium: 'codium', cursor: 'cursor' }[vscode.env.uriScheme];
    const env = editor && !process.env.KILN_EDITOR ? { KILN_EDITOR: `${editor} -g {file}:{line}` } : {};
    const started = session = new Session(kiln(), app, device, env);
    running(true);
    show('$(sync~spin) starting');
    started.on('status', e => output.appendLine(e.text));
    started.on('progress', e => show(`$(sync~spin) building ${e.done}/${e.total}`));
    started.on('log', e => output.appendLine(e.text));
    started.on('started', () => { mistakes.clear(); show('$(check) running'); });
    started.on('reloaded', e => { mistakes.clear(); show(`$(zap) reloaded${e.milliseconds ? ` in ${e.milliseconds} ms` : ''}`); });
    started.on('mistake', e => {
        output.appendLine(e.text);
        show('$(error) see Problems', e.text.split('\n')[0]);
        if (!showMistakes(e.text)) {
            show('$(error) failed', e.text.split('\n')[0]);
            vscode.window.showErrorMessage(e.text.split('\n')[0]);
        }
    });
    started.on('failed', text => vscode.window.showErrorMessage(`Could not start kiln: ${text}. Set kiln.path in the settings.`));
    started.on('end', () => {
        if (session !== started) return;
        session = null;
        running(false);
        state.hide();
    });
}

function terminal(name, ...args) {
    const t = vscode.window.createTerminal({ name, cwd: app ?? undefined });
    t.show();
    t.sendText([kiln(), ...args].map(w => /^[\w./-]+$/.test(w) ? w : `'${w.replaceAll("'", "'\\''")}'`).join(' '));
}

async function create() {
    const at = await vscode.window.showOpenDialog({ canSelectFolders: true, canSelectFiles: false, openLabel: 'Make the app in here' });
    if (!at) return;
    const name = await vscode.window.showInputBox({ prompt: 'The app\'s name', value: 'my_app', validateInput: v => /^[a-z][a-z0-9_]*$/.test(v) ? null : 'Small letters, digits and _' });
    if (!name) return;
    const id = await vscode.window.showInputBox({ prompt: 'Its Android package', value: `com.example.${name}` });
    if (!id) return;
    const dir = path.join(at[0].fsPath, name);
    await ask('create', dir, '--package', id);
    await vscode.commands.executeCommand('vscode.openFolder', vscode.Uri.file(dir));
}

function activate(context) {
    output = vscode.window.createOutputChannel('Kiln');
    mistakes = vscode.languages.createDiagnosticCollection('kiln');
    state = vscode.window.createStatusBarItem(vscode.StatusBarAlignment.Left, 1);
    state.command = 'kiln.devtools';
    chosen = vscode.window.createStatusBarItem(vscode.StatusBarAlignment.Left, 2);
    chosen.text = '$(device-mobile) Select device';
    chosen.command = 'kiln.device';
    chosen.show();
    const commands = {
        run, create,
        device: pickDevice,
        stop: () => session?.stop(),
        reload: () => session?.tell('reload'),
        restart: () => session?.tell('restart'),
        devtools: () => session?.tell('devtools'),
        test: async () => { app = await findApp(); if (app) terminal('Kiln tests', 'test'); },
        doctor: () => terminal('Kiln', 'doctor'),
    };
    const failed = e => vscode.window.showErrorMessage(e.message);
    for (const [name, action] of Object.entries(commands))
        context.subscriptions.push(vscode.commands.registerCommand(`kiln.${name}`, () => Promise.resolve(action()).catch(failed)));
    context.subscriptions.push(output, mistakes, state, chosen);
    vscode.commands.executeCommand('setContext', 'kiln.app', true);
    // For the tests: what is shown.
    return { state, chosen, use: id => { device = id; } };
}

async function deactivate() {
    const ending = session;
    if (!ending) return;
    const ended = new Promise(done => ending.on('end', done));
    ending.stop();
    await ended;
}

module.exports = { activate, deactivate };
