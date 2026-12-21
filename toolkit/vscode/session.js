// A running `kiln --json run`: what it says, one JSON value a line, and what it is told. Knows
// nothing of the editor, so it can be tested without one.
const { spawn } = require('node:child_process');
const { EventEmitter } = require('node:events');
const readline = require('node:readline');

// Compilers: "file:line:column: error: text"; Cargo: "error: text" and then "--> file:line:column".
function problems(text) {
    const found = [];
    let said = null;
    for (const line of text.split('\n')) {
        const here = /^(.+?):(\d+):(\d+): (fatal error|error|warning): (.*)$/.exec(line);
        if (here) {
            found.push({ file: here[1], line: +here[2], column: +here[3], warning: here[4] === 'warning', text: here[5] });
            continue;
        }
        const kotlin = /^([ew]): (?:file:\/\/)?(.+?):(\d+):(\d+):? (.*)$/.exec(line);
        if (kotlin) {
            found.push({ file: kotlin[2], line: +kotlin[3], column: +kotlin[4], warning: kotlin[1] === 'w', text: kotlin[5] });
            continue;
        }
        const rust = /^(error|warning)(?:\[\w+\])?: (.*)$/.exec(line);
        if (rust) said = rust;
        const at = /^\s*--> (.+?):(\d+):(\d+)$/.exec(line);
        if (at && said) {
            found.push({ file: at[1], line: +at[2], column: +at[3], warning: said[1] === 'warning', text: said[2] });
            said = null;
        }
    }
    return found;
}

class Session extends EventEmitter {
    // Emits each of the program's events by its name, and 'end' when it has ended.
    constructor(program, app, device, env = {}) {
        super();
        const args = ['--json', 'run', ...(device ? ['-d', device] : [])];
        this.process = spawn(program, args, { cwd: app, env: { ...process.env, ...env } });
        this.process.on('error', e => this.emit('failed', e.message));
        this.process.stdin.on('error', () => {});
        readline.createInterface({ input: this.process.stdout }).on('line', line => {
            let event;
            try { event = JSON.parse(line); } catch { event = { event: 'log', text: line }; }
            // 'error' is Node's own name for an event nobody may ignore.
            this.emit(event.event === 'error' ? 'mistake' : event.event ?? 'other', event);
        });
        readline.createInterface({ input: this.process.stderr }).on('line', text => this.emit('log', { text }));
        this.process.on('close', code => this.emit('end', code));
    }
    tell(word) { this.process.stdin.write(word + '\n'); }
    stop() { this.tell('quit'); }
}

module.exports = { Session, problems };
