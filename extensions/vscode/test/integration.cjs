'use strict';
// Runs inside a real, isolated VS Code extension host against the native server.
const vscode = require('vscode');
const fs = require('node:fs/promises');
const path = require('node:path');
const assert = require('node:assert/strict');
const delay = ms => new Promise(resolve => setTimeout(resolve, ms));
async function until(action, predicate, description, timeout = 90000) {
  const deadline = Date.now() + timeout;
  let last;
  while (Date.now() < deadline) {
    last = await action();
    if (predicate(last)) return last;
    await delay(300);
  }
  throw new Error(`Timeout: ${description}; last=${JSON.stringify(last)}`);
}
function hoverText(hovers) { return (hovers || []).flatMap(hover => hover.contents.map(content => typeof content === 'string' ? content : content.value || '')).join('\n'); }
function completionLabel(item) { return typeof item.label === 'string' ? item.label : item.label.label; }
function importRange(document, specifier) {
  const quote = document.getText().indexOf(`"${specifier}"`);
  assert.ok(quote >= 0, `fixture contains import ${specifier}`);
  return new vscode.Range(document.positionAt(quote + 1), document.positionAt(quote + 1 + specifier.length));
}
async function assertImportNavigation(document, specifier, target) {
  const range = importRange(document, specifier);
  const links = await vscode.commands.executeCommand('vscode.executeLinkProvider', document.uri, 10);
  const link = links?.find(value => value.target?.toString() === target.toString());
  assert.ok(link, `import ${specifier} has a link to ${target.toString()}`);
  assert.ok(link.range.isEqual(range), `link covers the path content of ${specifier}`);
  const definitions = await vscode.commands.executeCommand('vscode.executeDefinitionProvider', document.uri, range.start);
  const definition = definitions?.find(value => (value.targetUri || value.uri).toString() === target.toString());
  assert.ok(definition, `go to definition resolves import ${specifier}`);
  const selection = definition.targetSelectionRange || definition.range;
  assert.ok(selection.isEqual(new vscode.Range(0, 0, 0, 0)), 'the import opens the beginning of the module');
}
async function replace(document, contents) {
  const edit = new vscode.WorkspaceEdit();
  edit.replace(document.uri, new vscode.Range(document.positionAt(0), document.positionAt(document.getText().length)), contents);
  assert.equal(await vscode.workspace.applyEdit(edit), true);
}
exports.run = async function () {
  const report = [];
  try {
  const root = process.env.TEYRA_VSCODE_TEST_ROOT;
  assert.ok(root, 'isolated fixture root is provided');
  const extension = vscode.extensions.getExtension('teyra-local.teyra-language');
  assert.ok(extension, 'development extension is registered');
  const api = await extension.activate();
  assert.ok(api.getClient(), 'native language client started');
  const uri = vscode.Uri.file(path.join(root, 'main.te'));
  const document = await vscode.workspace.openTextDocument(uri);
  await vscode.window.showTextDocument(document);
  assert.equal(document.languageId, 'teyra');
  const original = await fs.readFile(uri.fsPath, 'utf8');
  const configuration = vscode.workspace.getConfiguration('teyra');
  const definitions = () => vscode.commands.executeCommand('vscode.executeDefinitionProvider', uri, document.positionAt(document.getText().indexOf('value();')));
  await configuration.update('target', 'macos', vscode.ConfigurationTarget.Workspace);
  await until(definitions, values => values?.some(value => (value.uri || value.targetUri).fsPath.endsWith('value.macos.te')), 'macOS definition');
  report.push('VS Code definition selects .macos.te');
  await assertImportNavigation(document, './value', vscode.Uri.file(path.join(root, 'value.macos.te')));
  report.push('import path link and definition select the macOS module');
  const hoverPosition = document.positionAt(document.getText().lastIndexOf('saved'));
  const hovers = await until(() => vscode.commands.executeCommand('vscode.executeHoverProvider', uri, hoverPosition), values => hoverText(values).includes('int'), 'inferred hover type');
  assert.ok(hoverText(hovers).includes('int'));
  report.push('compiler-inferred hover type');

  await fs.writeFile(path.join(root, 'broken_navigation.te'), 'import {missing} from "./missing_navigation_value";\nexport fn unavailable():int=>missing();\n');
  await replace(document, 'import {unavailable} from "./broken_navigation";\n' + original);
  const availableDefinitions = await definitions();
  const availableDefinition = availableDefinitions?.find(value => (value.uri || value.targetUri).fsPath.endsWith('value.macos.te'));
  assert.ok(availableDefinition, 'definition survives a missing import in another module');
  const availableRange = availableDefinition.targetSelectionRange || availableDefinition.range;
  assert.ok(availableRange.isEqual(new vscode.Range(0, 10, 0, 15)), 'definition selects the exported function name');
  await until(() => Promise.resolve(vscode.languages.getDiagnostics(uri)), values => values.some(value => value.message.includes('missing_navigation_value')), 'missing transitive import diagnostic');
  const availableCall = document.positionAt(document.getText().indexOf('value();') + 2);
  const availableHover = hoverText(await vscode.commands.executeCommand('vscode.executeHoverProvider', uri, availableCall));
  assert.match(availableHover, /\bfn value\(\):\s*int\b/, 'hover retains the imported signature after diagnostics report the broken module');
  report.push('navigation survives a missing transitive import');
  await replace(document, original);
  await until(() => Promise.resolve(vscode.languages.getDiagnostics(uri)), values => values.length === 0, 'missing import diagnostic clears');

  await configuration.update('target', 'windows', vscode.ConfigurationTarget.Workspace);
  await until(definitions, values => values?.some(value => (value.uri || value.targetUri).fsPath.endsWith('value.windows.te')), 'Windows definition');
  report.push('target change invalidates platform resolution');
  const missingImport = './missing_navigation_value';
  await replace(document, `import {missing} from "${missingImport}";\n${original}fn pathAsText():string=>"./value";\n`);
  await assertImportNavigation(document, './value', vscode.Uri.file(path.join(root, 'value.windows.te')));
  const missingPosition = importRange(document, missingImport).start;
  const plainPosition = document.positionAt(document.getText().lastIndexOf('"./value"') + 1);
  const importLinks = await vscode.commands.executeCommand('vscode.executeLinkProvider', uri, 10);
  assert.ok(!importLinks.some(link => link.range.contains(missingPosition)), 'unresolved imports have no link');
  assert.ok(!importLinks.some(link => link.range.contains(plainPosition)), 'ordinary string literals have no import link');
  const missingDefinitions = await vscode.commands.executeCommand('vscode.executeDefinitionProvider', uri, missingPosition);
  assert.equal(missingDefinitions?.length || 0, 0, 'unresolved imports have no definition');
  const plainDefinitions = await vscode.commands.executeCommand('vscode.executeDefinitionProvider', uri, plainPosition);
  assert.equal(plainDefinitions?.length || 0, 0, 'ordinary string literals have no import definition');
  report.push('import paths follow target switches and unresolved paths stay plain text');
  await until(() => vscode.languages.getDiagnostics(uri), values => values.some(value => value.message.includes(missingImport)), 'unresolved import still reports diagnostics');
  await replace(document, original);
  await until(() => vscode.languages.getDiagnostics(uri), values => values.length === 0, 'unresolved path diagnostic clears');
  const dependency = await vscode.workspace.openTextDocument(vscode.Uri.file(path.join(root, 'value.windows.te')));
  const dependencyDisk = await fs.readFile(dependency.uri.fsPath, 'utf8');
  await replace(dependency, 'export fn value():int=>"wrong";');
  await until(() => vscode.languages.getDiagnostics(uri), values => values.length > 0, 'unsaved dependent error');
  assert.equal(await fs.readFile(dependency.uri.fsPath, 'utf8'), dependencyDisk);
  report.push('unsaved dependency diagnostics without disk writes');
  await replace(dependency, 'export fn value():int=>9;');
  await until(() => vscode.languages.getDiagnostics(uri), values => values.length === 0, 'diagnostics clear after fix');
  const unicode = 'fn main():int{const emoji="😀";return "bad";}\r\n';
  await replace(document, unicode);
  const diagnostics = await until(() => Promise.resolve(vscode.languages.getDiagnostics(uri)), values => values.some(value => !value.message.includes('value.windows')), 'Unicode error');
  const diagnostic = diagnostics.find(value => !value.message.includes('value.windows'));
  assert.equal(diagnostic.range.start.line, 0);
  assert.equal(diagnostic.range.start.character, unicode.indexOf('return'), `UTF-16 diagnostic: ${diagnostic.message}`);
  report.push('UTF-16 diagnostic after emoji and CRLF');
  const incomplete = 'fn main(){const text="hi";text.\n';
  await replace(document, incomplete);
  const completion = await until(() => vscode.commands.executeCommand('vscode.executeCompletionItemProvider', uri, document.positionAt(incomplete.indexOf('text.') + 5), '.'), value => value?.items?.some(item => (typeof item.label === 'string' ? item.label : item.label.label) === 'length'), 'incomplete member completion');
  assert.ok(completion.items.length > 0);
  report.push('completion in an unfinished statement');
  const typingEditor = await vscode.window.showTextDocument(document);
  const importPrefix = '/* 🌿 */ import {trim} from "std/';
  await replace(document, importPrefix);
  const importCursor = document.positionAt(importPrefix.length);
  // The editor's incremental edit reaches didChange even when this isolated
  // window has no OS keyboard focus.
  assert.equal(await typingEditor.edit(edit => edit.insert(importCursor, 'te')), true);
  assert.equal(document.getText(), `${importPrefix}te`);
  const complete = (offset, trigger) => vscode.commands.executeCommand('vscode.executeCompletionItemProvider', uri, document.positionAt(offset), trigger);
  const stdCompletions = await complete(document.getText().length, '/');
  const textModule = stdCompletions.items.find(item => completionLabel(item) === 'std/text');
  assert.ok(textModule, 'standard module completion works before closing the quote');
  const textModuleRange = textModule.range?.replacing || textModule.range;
  assert.ok(textModuleRange.isEqual(new vscode.Range(document.positionAt(importPrefix.indexOf('std/')), document.positionAt(document.getText().length))));
  const localPath = 'import {value} from "./va";';
  await replace(document, localPath);
  assert.ok((await complete(localPath.indexOf('./va') + 4, '/')).items.some(item => completionLabel(item) === './value'));
  await replace(dependency, 'export fn overlayAnswer():int=>9; fn onlyLocal():int=>7; export fn value():int=>9;');
  const localNames = 'import {value, } from "./value";';
  await replace(document, localNames);
  const nameCompletions = (await complete(localNames.indexOf(' }') + 1, ',')).items.map(completionLabel);
  assert.ok(nameCompletions.includes('overlayAnswer'));
  assert.ok(!nameCompletions.includes('value') && !nameCompletions.includes('onlyLocal'));
  await replace(dependency, 'export fn value():int=>9;');
  const partialKeyword = 'fn main(){ret';
  await replace(document, partialKeyword);
  assert.ok((await complete(partialKeyword.length)).items.some(item => completionLabel(item) === 'return'));
  const localCode = 'import {value as availableValue} from "./value";\nfn main():int {const selected = 1; return sele;}';
  await replace(document, localCode);
  const localSuggestions = (await complete(localCode.lastIndexOf('sele') + 4)).items.map(completionLabel);
  assert.ok(localSuggestions.includes('selected') && localSuggestions.includes('availableValue'));

  const pendingImport = 'import { ThemePro';
  await replace(document, pendingImport);
  const namesBeforeSource = (await complete(pendingImport.length)).items;
  assert.ok(namesBeforeSource.some(item => completionLabel(item) === 'ThemeProvider' && item.detail === 'std/ui'));

  const moduleDeclaration = 'fn main():int {const editorLocal = 0; return editorLocal;}\ne';
  await replace(document, moduleDeclaration);
  const declarationItems = (await complete(moduleDeclaration.length)).items;
  assert.ok(declarationItems.some(item => completionLabel(item) === 'export fn' && item.insertText instanceof vscode.SnippetString));
  assert.ok(!declarationItems.some(item => completionLabel(item) === 'editorLocal'));

  await replace(dependency, 'export fn value():int=>9; export const editorChoice="new";');
  const openImport = 'import {value} from "./value";\nimport {e';
  await replace(document, openImport);
  const oneLetterNames = (await complete(openImport.length)).items;
  assert.ok(oneLetterNames.some(item => completionLabel(item) === 'editorChoice' && item.detail === './value'));
  assert.ok(oneLetterNames.some(item => completionLabel(item) === 'effect' && item.detail === 'std/reactivity'));

  const openExpression = 'import {value} from "./value";\nfn main():int {const editorLocal = 0; if true {} e; return 0;}';
  await replace(document, openExpression);
  const expressionItems = (await complete(openExpression.indexOf(' e;') + 2)).items;
  assert.ok(expressionItems.some(item => completionLabel(item) === 'editorLocal'));
  assert.ok(!expressionItems.some(item => completionLabel(item) === 'export fn'));
  const localAutoImport = expressionItems.find(item => completionLabel(item) === 'editorChoice');
  assert.deepEqual(localAutoImport?.additionalTextEdits?.map(edit => edit.newText), ['import { editorChoice } from "./value";\n']);
  await replace(dependency, 'export fn value():int=>9;');
  report.push('one-letter declaration, lexical, and import suggestions');

  const pendingTag = 'import {Node} from "std/ui";\nfn view():Node => <ThemePro />;';
  await replace(document, pendingTag);
  const autoImportItems = (await complete(pendingTag.indexOf('<ThemePro') + '<ThemePro'.length, '<')).items;
  const autoImport = autoImportItems.find(item => completionLabel(item) === 'ThemeProvider');
  assert.ok(autoImport, 'a standard component is offered before importing it');
  assert.deepEqual(autoImport.additionalTextEdits?.map(edit => edit.newText), ['import { ThemeProvider } from "std/ui";\n']);
  report.push('local names, named imports before from, and JSX auto imports');

  await configuration.update('target', 'auto', vscode.ConfigurationTarget.Workspace);
  const partialSdkPath = 'import {JavaVM} from "native/android/J';
  await replace(document, partialSdkPath);
  await until(() => complete(partialSdkPath.length, '/'), result => result?.items?.some(item => completionLabel(item) === 'native/android/JNI'), 'Android JNI path in Auto');
  await configuration.update('target', 'windows', vscode.ConfigurationTarget.Workspace);
  await until(() => complete(partialSdkPath.length, '/'), result => result && !result.items.some(item => completionLabel(item) === 'native/android/JNI'), 'explicit Windows target filters Android completions');
  report.push('unsaved typing completes syntax, standard and platform paths, SDK paths, and named imports');
  await replace(document, '/* 😀 */ import {trim} from "std/text";fn main():int{const text=trim(" hi ");return 0;}');
  const stdPath = vscode.Uri.parse('teyra-stdlib:/std/text.te');
  await assertImportNavigation(document, 'std/text', stdPath);
  const sourceEditor = await vscode.window.showTextDocument(document);
  const insideStdImport = importRange(document, 'std/text').start.translate(0, 2);
  sourceEditor.selection = new vscode.Selection(insideStdImport, insideStdImport);
  const standard = await until(async () => {
    const active = vscode.window.activeTextEditor?.document;
    if (active?.uri.toString() === stdPath.toString()) return active;
    // Open Link acts on the focused editor, which can differ from activeTextEditor in a test host.
    await vscode.commands.executeCommand('workbench.action.focusActiveEditorGroup');
    await vscode.commands.executeCommand('editor.action.openLink');
    return vscode.window.activeTextEditor?.document;
  }, active => active?.uri.toString() === stdPath.toString(), 'Open Link on the standard library import', 10000);
  assert.ok(standard.getText().includes('fn trim'));
  await vscode.window.showTextDocument(document);
  report.push('standard import links open source and use UTF-16 ranges');
  const stdDefinitions = await until(() => vscode.commands.executeCommand('vscode.executeDefinitionProvider', uri, document.positionAt(document.getText().lastIndexOf('trim'))), values => values?.some(value => (value.uri || value.targetUri).scheme === 'teyra-stdlib'), 'standard definition');
  const stdUri = stdDefinitions.map(value => value.uri || value.targetUri).find(value => value.scheme === 'teyra-stdlib');
  assert.equal(stdUri.toString(), stdPath.toString());
  report.push('read-only standard source provider');
  await replace(document, 'struct Box{value:int;}fn Box.render(self:&Self):int=>self.value;fn main():int=><Box value={1}/>;');
  await until(async () => { await vscode.commands.executeCommand('vscode.executeDocumentSymbolProvider', uri); return vscode.languages.getDiagnostics(uri); }, values => values.length === 0, 'JSX check');
  report.push('native JSX without macro imports or wrapper in .te');
  const tagDefinitions = await vscode.commands.executeCommand('vscode.executeDefinitionProvider', uri, document.positionAt(document.getText().lastIndexOf('<Box') + 1));
  assert.ok(tagDefinitions.length > 0);
  report.push('native JSX tag definition');
  await replace(document, 'struct Box{value:int;}fn Box.render(self:&Self):int=>self.value;fn main(){const saved=1;return <Box value=');
  const partial = await vscode.commands.executeCommand('vscode.executeCompletionItemProvider', uri, document.positionAt(document.getText().length));
  assert.ok(partial.items.some(item => (typeof item.label === 'string' ? item.label : item.label.label) === 'saved'));
  report.push('unfinished native JSX retains lexical completion');
  await configuration.update('target', 'macos', vscode.ConfigurationTarget.Workspace);
  const sdk = 'import {NSProcessInfo} from "native/macos/Foundation";fn probe():Result<string,string>{const info=NSProcessInfo.processInfo()?;return info.processName();}fn main():int=>0;';
  await replace(document, sdk);
  const sdkPath = vscode.Uri.parse('teyra-sdk:/native/macos/Foundation.te');
  await assertImportNavigation(document, 'native/macos/Foundation', sdkPath);
  const sdkDocument = await vscode.workspace.openTextDocument(sdkPath);
  assert.ok(sdkDocument.getText().includes('fn NSProcessInfo.processName'));
  report.push('native SDK import links open bundled declarations');
  const sdkDefinitions = await until(() => vscode.commands.executeCommand('vscode.executeDefinitionProvider', uri, document.positionAt(sdk.lastIndexOf('processName'))), values => values?.some(value => (value.uri || value.targetUri).scheme === 'teyra-sdk'), 'native SDK definition');
  const sdkUri = sdkDefinitions.map(value => value.uri || value.targetUri).find(value => value.scheme === 'teyra-sdk');
  assert.equal(sdkUri.toString(), sdkPath.toString());
  report.push('native SDK definitions open the bundled read-only declaration');
  const sdkCompletion = await vscode.commands.executeCommand('vscode.executeCompletionItemProvider', uri, document.positionAt(sdk.lastIndexOf('info.') + 5), '.');
  assert.ok(sdkCompletion.items.some(item => (typeof item.label === 'string' ? item.label : item.label.label) === 'processorCount'));
  assert.ok(!sdkCompletion.items.some(item => (typeof item.label === 'string' ? item.label : item.label.label) === '_handle'));
  report.push('native SDK member completion respects private fields');
  await until(() => vscode.commands.executeCommand('vscode.executeHoverProvider', uri, document.positionAt(sdk.lastIndexOf('processName'))), values => hoverText(values).includes('Result') && hoverText(values).includes('string'), 'native SDK hover');
  report.push('native SDK hover retains the actual Result signature');
  await configuration.update('target', 'windows', vscode.ConfigurationTarget.Workspace);
  await until(async () => { await vscode.commands.executeCommand('vscode.executeDocumentSymbolProvider', uri); return vscode.languages.getDiagnostics(uri); }, values => values.some(value => value.message.includes('unavailable for target windows')), 'native SDK target rejection');
  await configuration.update('target', 'macos', vscode.ConfigurationTarget.Workspace);
  await until(async () => { await vscode.commands.executeCommand('vscode.executeDocumentSymbolProvider', uri); return vscode.languages.getDiagnostics(uri); }, values => values.length === 0, 'native SDK target recovery');
  report.push('native SDK diagnostics reject and recover across target changes');
  await replace(document, 'fn main():int{const answer=42;return answer;}');
  const symbols = await vscode.commands.executeCommand('vscode.executeDocumentSymbolProvider', uri);
  assert.ok(symbols.some(value => value.name === 'main'));
  const edits = await vscode.commands.executeCommand('vscode.executeFormatDocumentProvider', uri, {tabSize: 4, insertSpaces: true});
  assert.ok(edits.length > 0);
  assert.equal(await fs.readFile(uri.fsPath, 'utf8'), original);
  report.push('document symbols and token-preserving formatting without saving');
  const editorFeatures = 'struct Widget{label:string;} fn consume(widget:Widget,count:int):int=>count; fn size(token:string)=>token.length; fn main():int{const written:int=0;const item=new Widget{label:"x"};const result=consume(item,2);return result+written;}';
  await replace(document, editorFeatures);
  const signaturePosition = document.positionAt(editorFeatures.indexOf('consume(item,') + 'consume(item,'.length);
  const signatures = await vscode.commands.executeCommand('vscode.executeSignatureHelpProvider', uri, signaturePosition, ',');
  assert.ok(signatures?.signatures?.some(value => value.label.includes('fn consume')));
  assert.equal(signatures.activeParameter, 1);
  report.push('checked signature help and active parameter through VS Code');
  const hintRange = new vscode.Range(document.positionAt(0), document.positionAt(editorFeatures.length));
  const hintLabel = hint => typeof hint.label === 'string' ? hint.label : hint.label.map(part => part.value).join('');
  const hints = await until(() => vscode.commands.executeCommand('vscode.executeInlayHintProvider', uri, hintRange), values => values?.some(hint => hintLabel(hint) === ': Widget'), 'checked inlay refresh');
  const hintLabels = hints.map(hintLabel);
  assert.ok(hintLabels.includes(': Widget'));
  assert.ok(hintLabels.includes(': int'));
  const sizeReturn = document.positionAt(editorFeatures.indexOf('string)=>') + 'string)'.length);
  assert.ok(hints.some(hint => hint.position.isEqual(sizeReturn) && hintLabel(hint) === ': int'));
  for (const annotated of ['widget:', 'count:', 'token:', 'written:', 'main():']) {
    const end = document.positionAt(editorFeatures.indexOf(annotated) + annotated.length - 1);
    assert.ok(!hints.some(hint => hint.position.isEqual(end)), `no duplicate inlay for ${annotated}`);
  }
  report.push('checked inlay types only appear at unwritten annotations');
  const itemUse = document.positionAt(editorFeatures.indexOf('consume(item,') + 'consume('.length);
  const highlights = await vscode.commands.executeCommand('vscode.executeDocumentHighlights', uri, itemUse);
  assert.ok(highlights.length >= 2);
  const references = await vscode.commands.executeCommand('vscode.executeReferenceProvider', uri, itemUse, {includeDeclaration: true});
  assert.ok(references.length >= 2);
  report.push('checked symbol highlights and references through VS Code');
  const rename = await vscode.commands.executeCommand('vscode.executeDocumentRenameProvider', uri, itemUse, 'renamedItem');
  assert.ok(rename.entries().some(([editUri, values]) => editUri.toString() === uri.toString() && values.length >= 2));
  assert.equal(await fs.readFile(uri.fsPath, 'utf8'), original);
  report.push('checked identity-based rename edits without applying them');
  // Workspace symbols are checked against a real workspace source here; the
  // protocol suite separately covers open-document overlay symbols.
  assert.equal(await document.save(), true);
  assert.equal(await fs.readFile(uri.fsPath, 'utf8'), editorFeatures);
  const workspaceSymbols = await vscode.commands.executeCommand('vscode.executeWorkspaceSymbolProvider', 'consume');
  assert.ok(workspaceSymbols.some(value => value.name === 'consume'));
  report.push('checked workspace symbol provider through VS Code');
  const rangeEdits = await vscode.commands.executeCommand('vscode.executeFormatRangeProvider', uri, new vscode.Range(new vscode.Position(0, 0), document.positionAt(editorFeatures.length)), {tabSize: 4, insertSpaces: true});
  assert.ok(rangeEdits.length > 0);
  assert.equal(await fs.readFile(uri.fsPath, 'utf8'), editorFeatures);
  report.push('range formatting through VS Code without saving');
  await fs.mkdir(path.join(root, 'src', 'model'), {recursive: true});
  await fs.writeFile(path.join(root, 'src', 'main.te'), 'import {value} from "@/model/value";fn main():int=>value();');
  await fs.writeFile(path.join(root, 'src', 'model', 'value.te'), 'export fn value():int=>7;');
  const nested = await vscode.workspace.openTextDocument(vscode.Uri.file(path.join(root, 'src', 'main.te')));
  await until(() => vscode.commands.executeCommand('vscode.executeDefinitionProvider', nested.uri, nested.positionAt(nested.getText().lastIndexOf('value'))), values => values?.some(value => (value.uri || value.targetUri).fsPath.endsWith(path.join('src','model','value.te'))), 'nested entry alias root');
  await assertImportNavigation(nested, '@/model/value', vscode.Uri.file(path.join(root, 'src', 'model', 'value.te')));
  report.push('nested src/main.te defines the same @/ root as the compiler');
  const configPath = path.join(root, 'project.json');
  const writeProject = defaultTarget => fs.writeFile(configPath, JSON.stringify({
    type: 'app', entry: 'src/main.te', defaultTarget,
    targets: {mac: 'aarch64-apple-macosx13.0', win: 'x86_64-pc-windows-msvc'}
  }));
  await configuration.update('target', 'windows', vscode.ConfigurationTarget.Workspace);
  await replace(document, original);
  await until(definitions, values => values?.some(value => (value.uri || value.targetUri).fsPath.endsWith('value.windows.te')), 'editor target before project.json');
  await writeProject('mac');
  await until(definitions, values => values?.some(value => (value.uri || value.targetUri).fsPath.endsWith('value.macos.te')), 'project.json default target');
  await writeProject('win');
  await until(definitions, values => values?.some(value => (value.uri || value.targetUri).fsPath.endsWith('value.windows.te')), 'edited project.json target');
  await assertImportNavigation(nested, '@/model/value', vscode.Uri.file(path.join(root, 'src', 'model', 'value.te')));
  await fs.unlink(configPath);
  report.push('project.json target changes and declared entry aliases are recognized');
  const restartText = 'fn main():int{const resumed="still open";return resumed.length;}';
  await replace(document, restartText);
  const restartHover = document.positionAt(restartText.lastIndexOf('resumed') + 2);
  assert.equal(await fs.readFile(uri.fsPath, 'utf8'), editorFeatures, 'restart fixture remains an unsaved buffer');
  await vscode.commands.executeCommand('teyra.restartServer');
  const restarted = api.getClient();
  assert.ok(restarted);
  await until(() => vscode.commands.executeCommand('vscode.executeHoverProvider', uri, restartHover), values => hoverText(values).includes('string'), 'hover after restart');
  report.push('client restart resynchronizes unsaved buffers');
  // Revert only isolated fixture documents, avoiding unsaved-close dialogs.
  for (const changed of [document, dependency]) {
    await vscode.window.showTextDocument(changed);
    await vscode.commands.executeCommand('workbench.action.files.revert');
  }
  await vscode.commands.executeCommand('workbench.action.closeAllEditors');
  await extension.exports.getClient().stop();
  await fs.writeFile(process.env.TEYRA_VSCODE_TEST_REPORT, JSON.stringify({passed: true, tests: report}, null, 2) + '\n');
  } catch (error) {
    const reportPath = process.env.TEYRA_VSCODE_TEST_REPORT;
    if (reportPath) {
      await fs.writeFile(reportPath, JSON.stringify({passed: false, tests: report, error: String(error?.stack || error)}, null, 2) + '\n').catch(() => {});
    }
    console.error(error?.stack || error);
    throw error;
  }
};
