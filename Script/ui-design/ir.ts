// The intermediate representation: one semantic tree, two renderers.
//
// The components describe WHAT the screen is (a panel holding a portrait and a text
// column; a choice row holding a number and a label). They must not describe how a
// browser draws it, or how the engine draws it -- that was the original mistake: the
// component tree carried <div class="text"> inside it, so the engine adapter had to
// re-derive the layout from HTML it did not write, and the two sides drifted apart
// by 20px in one place and 27px in another.
//
// Layout intent lives here in the engine's own vocabulary (box direction, spacing,
// padding, fill), because that is the vocabulary both renderers can honour:
//   render-html.ts   -> flex / absolute CSS
//   adapters/ya-yaui -> UIBoxSlot / UICanvasSlot
// Anything a renderer cannot express must fail its build, not silently approximate.

export type Align = 'start' | 'center' | 'end';

/** Where a frame attaches. Extend deliberately: each value is implemented twice. */
export type Anchor = 'bottom-center';

export type IrNode =
  | {
      kind: 'frame';
      name: string;
      anchor: Anchor;
      width: number;
      /** Side margin for a centred frame, bottom margin for a bottom-anchored one. */
      marginX: number;
      marginBottom: number;
      children: IrNode[];
    }
  | {
      kind: 'box';
      name: string;
      direction: 'row' | 'column';
      spacing: number;
      padding: [number, number];
      /** Fill takes the leftover along the parent's main axis; fixed does not. */
      size: 'fill' | 'fixed';
      cross: 'stretch' | 'start';
      width?: number;
      height?: number;
      background?: string;
      radius?: number;
      /** Hairline around the painted box. Sizes are OUTER sizes: the stroke is inside. */
      stroke?: number;
      /** Decoration drawn at the panel's leading edge, outside the padding. */
      accentBar?: number;
      accentColor?: string;
      children: IrNode[];
    }
  | {
      kind: 'text';
      name: string;
      text: string;
      size: number;
      color: string;
      align: Align;
      wrap: boolean;
      /** Line box height as a multiple of the font size; both renderers use it. */
      lineHeight: number;
    }
  | { kind: 'image'; name: string; width: number; height: number; background: string };

export function frame(name: string, spec: Omit<Extract<IrNode, { kind: 'frame' }>, 'kind' | 'name' | 'children'>, children: IrNode[]): IrNode {
  return { kind: 'frame', name, children, ...spec };
}

export function box(
  name: string,
  spec: Omit<Extract<IrNode, { kind: 'box' }>, 'kind' | 'name' | 'children'>,
  children: IrNode[],
): IrNode {
  return { kind: 'box', name, children, ...spec };
}

export function text(
  name: string,
  value: string,
  spec: Omit<Extract<IrNode, { kind: 'text' }>, 'kind' | 'name' | 'text'>,
): IrNode {
  return { kind: 'text', name, text: value, ...spec };
}

export function image(name: string, spec: Omit<Extract<IrNode, { kind: 'image' }>, 'kind' | 'name'>): IrNode {
  return { kind: 'image', name, ...spec };
}
