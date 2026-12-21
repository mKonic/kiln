// Runs in VS Code (see tools/vscode-test): the extension with a real app on this computer.
const assert = require('node:assert');
const fs = require('node:fs');
const path = require('node:path');
const vscode = require('vscode');
const { problems } = require('../session');

async function until(what, ready) {
    for (let i = 0; i < 1200; ++i) {
        const value = await ready();
        if (value) return value;
        await new Promise(r => setTimeout(r, 250));
    }
    throw new Error(`never happened: ${what}`);
}

// The editor's own exit code does not tell: the result is a file.
exports.run = async () => {
    let result = 'passed';
    try { await test(); } catch (e) { result = e.stack; }
    fs.writeFileSync(process.env.KILN_TEST_RESULT, result + '\n');
    await vscode.commands.executeCommand('workbench.action.closeWindow');
};

async function test() {
    assert.deepEqual(problems('/a/b.cpp:3:7: error: expected x\n  3 | y'), [{ file: '/a/b.cpp', line: 3, column: 7, warning: false, text: 'expected x' }]);
    assert.deepEqual(problems('error[E0425]: no v\n  --> src/lib.rs:4:9'), [{ file: 'src/lib.rs', line: 4, column: 9, warning: false, text: 'no v' }]);
    assert.deepEqual(problems('e: file:///a/B.kt:5:2 Unresolved'), [{ file: '/a/B.kt', line: 5, column: 2, warning: false, text: 'Unresolved' }]);

    const dir = vscode.workspace.workspaceFolders[0].uri.fsPath;
    const file = vscode.Uri.file(path.join(dir, 'src/Counter.cpp'));
    const editor = await vscode.window.showTextDocument(file);
    const { exports: it } = vscode.extensions.getExtension('kiln.kiln');
    it.use('desktop');
    const change = async text => {
        const all = new vscode.Range(0, 0, editor.document.lineCount, 0);
        await editor.edit(e => e.replace(all, text));
        await editor.document.save();
    };
    const good = fs.readFileSync(file.fsPath, 'utf8');
    try {
        await vscode.commands.executeCommand('kiln.run');
        await until('running', () => it.state.text.includes('running'));
        await change(good + '\n// more\nstatic int more = 1;\n');
        await until('reloaded', () => /reloaded in|running/.test(it.state.text) && it.state.text);
        await change(good + '\nint wrong = nothing;\n');
        const found = await until('a problem', () => vscode.languages.getDiagnostics(file).find(d => d.source === 'kiln'));
        assert.match(found.message, /nothing/);
        await change(good);
        await until('no problem', () => !vscode.languages.getDiagnostics(file).some(d => d.source === 'kiln'));
        await vscode.commands.executeCommand('kiln.restart');
        await until('running again', () => it.state.text.includes('running'));
        await vscode.commands.executeCommand('kiln.stop');
        await new Promise(r => setTimeout(r, 1500));
        await vscode.commands.executeCommand('kiln.run');
        await until('running a second time', () => it.state.text.includes('running'));
        await vscode.commands.executeCommand('kiln.stop');
    } finally {
        fs.writeFileSync(file.fsPath, good);
    }
}
