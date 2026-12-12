const assert = require('node:assert/strict');
const bytes = require('node:fs').readFileSync(process.argv[2]);
const core = new WebAssembly.Instance(new WebAssembly.Module(bytes)).exports;
const inputs = [];
const outputs = [];
for (let i = 0; i < 10000; ++i) {
    const args = [
        160 * Math.sin(i / 47), 85 * Math.cos(i / 33),
        i % 177 ? 1000 / [30, 60, 120, 240][i % 4] : 55,
        i % 101, 0.1 + (i % 20) / 10
    ];
    inputs.push(args.join(' '));
    core.step(...args, 32, 1);
    outputs.push(core.dx() + ' ' + core.dy());
}
const native = require('node:child_process').execFileSync(process.argv[3], {
    input: inputs.join('\n') + '\n', encoding: 'utf8'
}).trim().split(/\r?\n/);
assert.equal(native.length, outputs.length);
outputs.forEach((value, i) => assert.equal(value, native[i], 'Mismatch at update ' + i + ': ' + inputs[i]));
console.log('Native and WebAssembly agreed on all 10000 updates');
