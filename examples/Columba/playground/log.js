// Turns the runner frame's lines into log entries for the page.

const SYNTAX = /^Syntax Error: (.*) at line (\d+), column \d+(?:, in file: .*?)?\.?$/;
const PARSER = /^Parser Error: (.*) at line (\d+), column \d+$/;
const WHERE = /^\[line (\d+|\?)\] in (.+)$/;
const NOISE = /^(?:StandardSystemImpl|Interpret result|Check VM error messages|AST parsing failed)/;

export function createLog(limit = 500) {
  let list = [];
  let bc = [];
  let running = false;

  function add(kind, text) {
    list.push({ kind, text });
    if (list.length > limit) list = list.slice(list.length - limit);
  }

  function error(body) {
    let m = SYNTAX.exec(body) || PARSER.exec(body);
    if (m) return add('error', `line ${m[2]}: ${m[1]}`);
    m = WHERE.exec(body);
    if (m) {
      if (m[1] === '?') return;
      const name = m[2];
      const top = name === 'script' || /^<script #\d+>$/.test(name);
      return add('where', top ? `at line ${m[1]}` : `at line ${m[1]}, in ${name}`);
    }
    if (NOISE.test(body)) return;
    add('error', body);
  }

  return {
    push(stream, text) {
      if (stream === 'out') {
        if (text.startsWith('@pg:bc ')) bc.push(text.slice(7));
        else if (text === '@pg:run') running = true;
        else if (text.startsWith('@pg:out ')) add('print', text.slice(8));
        else if (text === '@pg:out') add('print', '');
        // Any other line is the engine's own stdout, not the script's: dropped
      } else if (stream === 'err') {
        if (text === '@pg:stopped') add('stopped', 'The program stopped.');
        else if (text.startsWith('@pg:error ')) error(text.slice(10));
      }
    },
    note(text) { add('note', text); },
    entries() { return list.slice(); },
    bytecode() { return bc.join('\n'); },
    started() { return running; },
  };
}
