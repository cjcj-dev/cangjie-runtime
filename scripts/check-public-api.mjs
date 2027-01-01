import { mkdirSync, readdirSync, readFileSync, writeFileSync } from 'node:fs';
import { join } from 'node:path';
import { fileURLToPath } from 'node:url';

const root = fileURLToPath(new URL('../', import.meta.url));
const sources = join(root, 'stdlib/libs/std');
const baseline = join(root, 'api/public_surface.txt');
const next = join(root, 'api/next');

function* sourceFiles(dir) {
    for (const entry of readdirSync(dir, { withFileTypes: true })) {
        const path = join(dir, entry.name);
        if (entry.isDirectory()) {
            if (!['test', 'tests'].includes(entry.name)) yield* sourceFiles(path);
        } else if (entry.name.endsWith('.cj') && !entry.name.endsWith('_test.cj')) {
            yield path;
        }
    }
}

// Only keep file-scope tokens. In particular, neither a member nor a macro's
// quote(...) template is a top-level declaration, regardless of indentation.
function topLevel(text, file) {
    const tokens = [];
    const lex = /\/\/[^\r\n]*|\/\*|#+["']|"""|'''|["']|\\[()]|`[^`\r\n]+`|[_\p{ID_Start}]\p{ID_Continue}*|\S/gu;

    function skipComment() {
        const marker = /\/\*|\*\//g;
        marker.lastIndex = lex.lastIndex;
        let depth = 1;
        while (depth) {
            const match = marker.exec(text);
            if (!match) throw new Error(`${file}: unterminated block comment`);
            depth += match[0] === '/*' ? 1 : -1;
        }
        lex.lastIndex = marker.lastIndex;
    }

    function skipString(open) {
        if (open.startsWith('#')) {
            const end = text.indexOf(open.at(-1) + open.slice(0, -1), lex.lastIndex);
            if (end < 0) throw new Error(`${file}: unterminated raw string`);
            lex.lastIndex = end + open.length;
            return;
        }
        while (lex.lastIndex < text.length) {
            const i = lex.lastIndex;
            if (text.startsWith(open, i)) {
                lex.lastIndex += open.length;
                return;
            }
            if (text[i] === '\\') lex.lastIndex += 2;
            else if (text.startsWith('${', i)) {
                lex.lastIndex += 2;
                scan('}'); // Interpolations can themselves contain strings and comments.
            } else lex.lastIndex++;
        }
        throw new Error(`${file}: unterminated string`);
    }

    function scan(end) {
        let match;
        while ((match = lex.exec(text))) {
            const word = match[0];
            if (word === end) return;
            if (word.startsWith('//')) continue;
            if (word === '/*') skipComment();
            else if (/["']$/.test(word)) skipString(word);
            else if (word === '(') scan(')');
            // quote(...) can contain unmatched braces and brackets.
            else if (end === ')') continue;
            else if (word === '{') scan('}');
            else if (word === '[') scan(']');
            else if (['}', ']', ')'].includes(word)) throw new Error(`${file}: unexpected ${word}`);
            else if (!end) tokens.push(word);
        }
        if (end) throw new Error(`${file}: missing ${end}`);
    }

    scan();
    return tokens;
}

const kinds = new Set(['class', 'struct', 'enum', 'interface', 'type', 'func', 'var', 'let', 'extend', 'macro', 'const']);
const modifiers = new Set(['abstract', 'open', 'sealed', 'static', 'unsafe', 'exclave', 'foreign', 'operator']);

function collect(file, surface) {
    const tokens = topLevel(readFileSync(file, 'utf8'), file);
    function name(i) {
        const word = tokens[i];
        if (!word || !/^[`_\p{ID_Start}]/u.test(word)) throw new Error(`${file}: expected name after ${tokens[i - 1]}`);
        return word.startsWith('`') ? word.slice(1, -1) : word;
    }
    function qualified(i) {
        let result = name(i);
        while (tokens[i + 1] === '.') {
            i += 2;
            result += '.' + name(i);
        }
        return result;
    }

    if (!tokens.includes('public')) return;
    const pkg = tokens.indexOf('package');
    if (pkg < 0) throw new Error(`${file}: missing package declaration`);
    const prefix = `pkg ${qualified(pkg + 1)} | `;
    for (let i = pkg + 1; i < tokens.length; i++) {
        if (tokens[i] !== 'public') continue;
        i++;
        if (tokens[i] === 'import') continue;
        while (modifiers.has(tokens[i]) || (tokens[i] === 'const' && kinds.has(tokens[i + 1]))) i++;
        const kind = tokens[i++];
        if (!kinds.has(kind)) throw new Error(`${file}: unsupported public declaration: ${kind}`);
        if (kind === 'extend' && tokens[i] === '<') {
            // extend<T> Container<T> is registered under Container, not T.
            while (i < tokens.length && tokens[i] !== '>') i++;
            i++;
        }
        surface.add(prefix + kind + ' ' + (kind === 'extend' ? qualified(i) : name(i)));
    }
}

function check() {
    const args = process.argv.slice(2);
    if (args.length && (args.length !== 1 || args[0] !== '--update')) {
        throw new Error('Usage: node scripts/check-public-api.mjs [--update]');
    }
    const live = new Set();
    for (const file of sourceFiles(sources)) collect(file, live);
    if (args[0] === '--update') {
        if (!live.size) throw new Error(`Refusing to write an empty snapshot for ${sources}`);
        mkdirSync(next, { recursive: true });
        writeFileSync(baseline, [...live].sort().join('\n') + '\n');
        console.log(`Updated api/public_surface.txt (${live.size} declarations)`);
        return;
    }

    const expected = new Set();
    const fragments = readdirSync(next).filter(f => f.endsWith('.txt')).map(f => join(next, f));
    for (const file of [baseline, ...fragments]) {
        for (const line of readFileSync(file, 'utf8').split(/\r?\n/)) {
            if (line.trim() && !line.trimStart().startsWith('#')) expected.add(line.trim());
        }
    }
    if (!expected.size) throw new Error('Empty API registry');
    const added = [...live].filter(key => !expected.has(key)).sort();
    const removed = [...expected].filter(key => !live.has(key)).sort();
    if (added.length) {
        console.error('UNREGISTERED public declarations:');
        for (const key of added) console.error(`+ ${key}`);
        console.error('Make them internal or register the lines (without +) in api/next/<slug>.txt and add a doc/next/ release note fragment.');
    }
    if (removed.length) {
        console.error('REMOVED public declarations (potential breaking API change!):');
        for (const key of removed) console.error(`- ${key}`);
    }
    if (added.length || removed.length) process.exitCode = 1;
    else console.log(`Public API OK (${live.size} declarations)`);
}

try {
    check();
} catch (error) {
    console.error(`Public API check failed: ${error.message}`);
    process.exitCode = 1;
}
