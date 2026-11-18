// IR -> HTML/CSS. One of the two renderers; adapters/ya-yaui is the other.
//
// Every rule here has a counterpart there, in the same vocabulary:
//   box.direction  -> flex-direction / _direction
//   box.spacing    -> gap            / _spacing
//   box.padding    -> padding        / _padding
//   box.size fill  -> flex: 1 1 0    / UIBoxSlot sizeRule Fill + weight
//   box.cross      -> align-self     / crossAlignment
//   frame anchor   -> absolute+bottom / UICanvasSlot anchor
// If you add a rule, add it to both, or the screens stop being the same screen.
import type { IrNode } from './ir';
import { theme } from './theme';

const px = (n: number) => `${n}px`;

function styleOf(node: Extract<IrNode, { kind: 'box' }>): string {
  const parts = [
    'box-sizing: border-box',
    `display: flex`,
    `flex-direction: ${node.direction === 'row' ? 'row' : 'column'}`,
    `gap: ${px(node.spacing)}`,
    `padding: ${px(node.padding[1])} ${px(node.padding[0])}`,
    node.cross === 'stretch' ? 'align-self: stretch' : 'align-self: flex-start',
    node.size === 'fill' ? 'flex: 1 1 0' : 'flex: 0 0 auto',
  ];
  if (node.height !== undefined) parts.push(`height: ${px(node.height)}`, 'align-items: center');
  if (node.width !== undefined) parts.push(`width: ${px(node.width)}`);
  if (node.background) parts.push(`background: ${node.background}`);
  if (node.radius !== undefined) parts.push(`border-radius: ${px(node.radius)}`);
  if (node.background) parts.push(`border: ${theme.shape.stroke === 2 ? 1 : 1}px solid ${theme.color.stroke}`);
  if (node.accentBar !== undefined) parts.push('position: relative');
  return parts.join('; ');
}

function accentHtml(node: Extract<IrNode, { kind: 'box' }>): string {
  if (node.accentBar === undefined) return '';
  const css = [
    'position: absolute',
    'left: 0',
    `top: ${px(node.padding[1])}`,
    `bottom: ${px(node.padding[1])}`,
    `width: ${px(node.accentBar)}`,
    `background: ${node.accentColor}`,
    'border-radius: 2px',
  ].join('; ');
  return `<div style="${css}"></div>`;
}

/** An overlay child is placed inside the parent's padding box, not in the flow. */
function overlayStyle(overlay: { hAlign: string; vAlign: string; padding: [number, number] }): string {
  const side = (align: string) => (align === 'end' ? 'flex-end' : align === 'center' ? 'center' : 'flex-start');
  return [
    'position: absolute',
    `left: ${px(overlay.padding[0])}`,
    `right: ${px(overlay.padding[0])}`,
    `bottom: ${px(overlay.padding[1])}`,
    'display: flex',
    `justify-content: ${side(overlay.hAlign)}`,
    `align-items: ${side(overlay.vAlign)}`,
  ].join('; ');
}

function renderNode(node: IrNode): string {
  switch (node.kind) {
    case 'text': {
      const css = [
        `font-size: ${px(node.size)}`,
        `color: ${node.color}`,
        `text-align: ${node.align === 'start' ? 'left' : node.align === 'center' ? 'center' : 'right'}`,
        `line-height: ${node.lineHeight}`,
        node.wrap ? 'white-space: normal' : 'white-space: nowrap',
        node.wrap || node.align === 'end' ? 'align-self: stretch' : 'align-self: flex-start',
        'flex: 0 0 auto',
      ].join('; ');
      return `<div data-ir="${node.name}" style="${css}">${node.text}</div>`;
    }
    case 'image': {
      const css = [
        `width: ${px(node.width)}`, `height: ${px(node.height)}`,
        'box-sizing: border-box',
        `background: ${node.background}`, 'flex: 0 0 auto',
        `border: 1px solid ${theme.color.stroke}`, 'border-radius: 4px',
      ].join('; ');
      return `<div data-ir="${node.name}" style="${css}"></div>`;
    }
    case 'box': {
      const css = styleOf(node);
      const kids = node.children
        .map((child) => {
          const overlay = (child as any).overlay;
          if (!overlay) return renderNode(child);
          // Rendered inside a positioned wrapper so the child keeps its own layout.
          return `<div style="${overlayStyle(overlay)}">${renderNode(child)}</div>`;
        })
        .join('');
      return `<div data-ir="${node.name}" style="${css}">${accentHtml(node)}${kids}</div>`;
    }
    case 'frame': {
      const css = [
        'position: relative',
        `width: ${px(theme.frame.width)}`,
        `height: ${px(theme.frame.height)}`,
        `background: ${theme.color.canvas}`,
        'overflow: hidden',
      ].join('; ');
      const panelCss = [
        'position: absolute',
        'left: 50%',
        'transform: translateX(-50%)',
        `bottom: ${px(node.marginBottom)}`,
        `width: ${px(node.width)}`,
        'display: flex',
        'flex-direction: column',
      ].join('; ');
      return `<div style="${css}"><div style="${panelCss}">${node.children.map(renderNode).join('')}</div></div>`;
    }
    default:
      throw new Error('unhandled IR node: ' + (node as any).kind);
  }
}

/** A single screen at 1:1 -- what a comparison against an engine frame needs. */
export function renderScreen(node: IrNode): string {
  return renderNode(node);
}

/** The review sheet: several screens as scaled thumbnails in a document page. */
export function renderBoard(screens: { state: string; note: string; html: string }[]): string {
  const items = screens
    .map(
      (screen) => `<figure class="frame"><div class="shot" style="width: ${theme.frame.width * 0.34}px; height: ${theme.frame.height * 0.34}px; overflow: hidden; border: 1px solid ${theme.color.rule}; border-radius: 4px">
        <div style="transform: scale(0.34); transform-origin: top left">${screen.html}</div>
      </div><figcaption><b>${screen.state}</b> — ${screen.note}</figcaption></figure>`,
    )
    .join('\n');
  return `<!DOCTYPE html>
<html lang="zh-CN"><head><meta charset="utf-8"><title>dialogue</title>
<style>
  body { margin: 0; padding: 40px 48px; background: ${theme.color.page}; color: ${theme.color.pageInk};
         font-family: ui-sans-serif, system-ui, -apple-system, "Segoe UI", sans-serif; }
  .frame { margin: 0 0 28px; }
  figcaption { font-size: 12px; color: ${theme.color.pageMuted}; margin-top: 6px; }
</style></head><body>${items}</body></html>`;
}
