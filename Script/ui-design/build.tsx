// Build: components -> IR -> two renderings.
//
//   1. pages/dialogue.ir.json      the semantic tree both renderers consume
//   2. pages/dialogue.html         the review board (scaled thumbnails)
//   3. pages/dialogue.<state>.html one state at 1:1, for comparing against a frame
//
// The IR is the artifact to diff and to archive: if two runs of this produce the same
// ir.json, the screens are the same screens. Nothing here reads CSS back.
import { Dialogue } from './components';
import { renderBoard, renderScreen } from './render-html';
import { dialogueScreens } from './system/screens/dialogue';
import type { IrNode } from './ir';

const built = dialogueScreens.map((screen) => ({
  state: screen.state,
  note: screen.note,
  ir: Dialogue(screen.props),
}));

await Bun.write(new URL('./pages/dialogue.ir.json', import.meta.url), JSON.stringify(built, null, 2));

const pages = built.map((entry) => ({ state: entry.state, note: entry.note, html: renderScreen(entry.ir) }));
await Bun.write(new URL('./pages/dialogue.html', import.meta.url), renderBoard(pages));

for (const page of pages) {
  const single = `<!DOCTYPE html>
<html lang="zh-CN"><head><meta charset="utf-8"><title>${page.state}</title>
<style>body { margin: 0; padding: 0; background: #0d0f0e }</style>
</head><body>${page.html}</body></html>`;
  await Bun.write(new URL(`./pages/dialogue.${page.state}.html`, import.meta.url), single);
}

// The old adapter input stays for one step: it is what adapters/ya-yaui reads until it
// consumes the IR. Emitting both lets the two be compared byte for byte in between.
const trees = dialogueScreens.map((screen) => ({ state: screen.state, note: screen.note, tree: null }));
await Bun.write(new URL('./pages/dialogue.screens.json', import.meta.url), JSON.stringify(trees, null, 2));

const assertNoScript = (html: string, where: string) => {
  if (html.includes('<script')) throw new Error(`${where} contains <script>: the output must be a document, not an app`);
};
for (const page of pages) assertNoScript(page.html, page.state);

console.log('built: pages/dialogue.ir.json, pages/dialogue.html (+ ' + pages.length + ' single-state pages)');
