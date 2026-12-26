'use strict';

const {test} = require('node:test');
const assert = require('node:assert/strict');
const os = require('node:os');
const {containsLocalPath} = require('../scripts/package.cjs');

test('packaging rejects personal build paths in language server metadata', () => {
  for (const value of ['/Users/example/project/file.o', '/home/example/project/file.o',
    'C:\\Users\\example\\project\\file.obj', '/private/var/folders/ab/test/project.o']) {
    assert.equal(containsLocalPath(Buffer.from('\0' + value + '\0')), true);
  }
  assert.equal(containsLocalPath(Buffer.from(os.homedir() + '/project', 'utf16le')), true);
  assert.equal(containsLocalPath(Buffer.from('/usr/lib/libSystem.B.dylib\0std/text/index.te')), false);
});
