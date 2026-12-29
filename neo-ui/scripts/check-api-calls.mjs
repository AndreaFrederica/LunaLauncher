// SPDX-License-Identifier: MPL-2.0
// Compare literal frontend calls with a capture from tests/api_contract_snapshot.py.
import ts from 'typescript';
import { readFileSync, readdirSync } from 'node:fs';
import { parse } from 'vue/compiler-sfc';

const { operations } = JSON.parse(readFileSync(process.argv[2], 'utf8'));
const catalog = new Map(operations.map(op => [op.name, op.inputSchema]));
// McpServer handles this directly, outside the operation registry.
if (!catalog.has('scheduler.status')) catalog.set('scheduler.status', { properties: {}, additionalProperties: false });
const used = new Set();
let calls = 0, issues = 0, partial = 0;
const root = new URL('../src/', import.meta.url);
for (const file of readdirSync(root, { recursive: true })) {
  if (!file.endsWith('.ts') && !file.endsWith('.vue')) continue;
  const source = readFileSync(new URL(file, root), 'utf8');
  const blocks = file.endsWith('.vue') ? parse(source, { filename: file, pad: 'line' }).descriptor : null;
  for (const block of blocks ? [blocks.script, blocks.scriptSetup].filter(Boolean) : [{ content: source }]) {
    const tree = ts.createSourceFile(file, block.content, ts.ScriptTarget.Latest, true, ts.ScriptKind.TS);
    function visit(node) {
      ts.forEachChild(node, visit);
      if (!ts.isCallExpression(node)) return;
      const name = ts.isPropertyAccessExpression(node.expression) ? node.expression.name.text : node.expression.getText(tree);
      if (!['execute', 'call', 'catalogExecute', 'run'].includes(name)) return;
      const [op, args] = node.arguments;
      check(node, op, args);
      if (op && ts.isStringLiteralLike(op) && op.text === 'neo.task.start' && args && ts.isObjectLiteralExpression(args)) {
        const field = key => args.properties.find(p => p.name?.text === key);
        const nested = field('operation');
        const params = field('parameters');
        check(node, nested?.initializer, params?.initializer || params);
      }
    }
    function check(node, op, args) {
      if (!op || !ts.isStringLiteralLike(op) || !op.text.includes('.')) return;
      calls++;
      used.add(op.text);
      const schema = catalog.get(op.text);
      function report(problem) {
        issues++;
        console.log(file + ':' + (tree.getLineAndCharacterOfPosition(node.getStart()).line + 1), op.text, problem);
      }
      if (!schema) return report(catalog.has(op.text) ? 'missing input schema' : 'unknown operation');
      if (args && !ts.isObjectLiteralExpression(args)) { partial++; return; }
      const keys = new Set();
      let dynamic = false;
      for (const prop of args?.properties || []) {
        if (!prop.name || ts.isComputedPropertyName(prop.name)) { dynamic = true; continue; }
        const key = prop.name.text;
        keys.add(key);
        if (schema.additionalProperties === false && !Object.hasOwn(schema.properties || {}, key)) report('unexpected ' + key);
        const expected = schema.properties?.[key]?.type;
        const value = prop.initializer;
        if (!value || typeof expected !== 'string') continue;
        const type = ts.isStringLiteralLike(value) ? 'string' : ts.isNumericLiteral(value) ? 'number'
          : ts.isArrayLiteralExpression(value) ? 'array' : ts.isObjectLiteralExpression(value) ? 'object'
          : [ts.SyntaxKind.TrueKeyword, ts.SyntaxKind.FalseKeyword].includes(value.kind) ? 'boolean' : null;
        if (type && type !== expected && !(expected === 'integer' && type === 'number' && Number.isInteger(Number(value.text)))) {
          report(key + ' expects ' + expected + ', got ' + type);
        }
      }
      if (dynamic) partial++;
      if (!dynamic) for (const key of schema.required || []) if (!keys.has(key)) report('missing ' + key);
    }
    visit(tree);
  }
}
console.log({ calls, operations: used.size, partial, issues });
if (issues) process.exitCode = 1;
