'use strict';

const sourcePattern = '**/*.te';
const metadataPatterns = ['**/project.json', '**/teyra.json', '**/teyra.lock'];

function createWatchers(workspace, RelativePattern) {
  const watchers = [];
  try {
    watchers.push(workspace.createFileSystemWatcher(sourcePattern));
    for (const folder of workspace.workspaceFolders || []) {
      for (const pattern of metadataPatterns) {
        watchers.push(workspace.createFileSystemWatcher(new RelativePattern(folder, pattern)));
      }
    }
    return watchers;
  } catch (error) {
    disposeWatchers(watchers);
    throw error;
  }
}

function disposeWatchers(watchers) {
  for (const watcher of watchers) watcher.dispose();
}

module.exports = {createWatchers, disposeWatchers, sourcePattern, metadataPatterns};
