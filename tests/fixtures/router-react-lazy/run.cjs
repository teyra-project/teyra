// Pinned React 19.2.6 lazy/Suspense runtime observations for NAV-02.
// Run from the pinned Virentia workspace with NODE_PATH pointing at its
// packages/react/node_modules. The script writes tab-separated records to the
// path in VEYRA_REACT_LAZY_TRACE.
const fs = require('fs');
const React = require('react');
const {renderToStaticMarkup} = require('react-dom/server');

(async () => {
  const output = [];
  let calls = 0;
  let resolve;
  const promise = new Promise(r => { resolve = r; });
  const Lazy = React.lazy(() => { calls += 1; return promise; });
  const App = () => React.createElement(React.Suspense,
    {fallback: React.createElement('span', null, 'waiting')},
    React.createElement(Lazy));

  output.push('version\t' + React.version);
  output.push('pending\t' + renderToStaticMarkup(React.createElement(App)));
  resolve({default: () => React.createElement('span', null, 'loaded')});
  await promise;
  output.push('ready\t' + renderToStaticMarkup(React.createElement(App)));
  output.push('calls\t' + calls);
  output.push('reuse\t' + renderToStaticMarkup(React.createElement(App)));

  const loader = () => Promise.resolve({default: () => React.createElement('span', null, 'shared')});
  let firstCalls = 0;
  let secondCalls = 0;
  const First = React.lazy(() => { firstCalls += 1; return loader(); });
  const Second = React.lazy(() => { secondCalls += 1; return loader(); });
  const Twin = () => React.createElement(React.Suspense, {fallback: null},
    React.createElement('div', null, React.createElement(First), React.createElement(Second)));
  await Promise.all([Promise.resolve(), Promise.resolve()]);
  const pendingTwin = renderToStaticMarkup(React.createElement(Twin));
  output.push('twin-pending\t' + pendingTwin);
  await new Promise(resolveTurn => setImmediate(resolveTurn));
  await new Promise(resolveTurn => setImmediate(resolveTurn));
  output.push('twin-ready\t' + renderToStaticMarkup(React.createElement(Twin)));
  output.push('twin-calls\t' + firstCalls + ',' + secondCalls);

  const text = output.join('\n') + '\n';
  const target = process.env.VEYRA_REACT_LAZY_TRACE;
  if (target) { fs.writeFileSync(target, text); }
  process.stdout.write(text);
})().catch(error => { console.error(error); process.exitCode = 1; });
