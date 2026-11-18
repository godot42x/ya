// The design system's components, expressed in the IR -- never in HTML.
//
// A component says WHAT the screen is. Two renderers turn that into pixels:
// render-html.ts (flex/absolute CSS) and adapters/ya-yaui (UIBoxSlot/UICanvasSlot).
// The rule that keeps them equal: a component may only use what both can express.
// The hint used to be position:absolute inside the panel, which the engine tree
// cannot say without an overlay slot -- so it became a flow footer instead. When the
// vocabulary is too small, extend the vocabulary, never one renderer.
import { box, frame, image, text, type IrNode } from './ir';
import { theme } from './theme';

const pad = theme.space.lg;      // 20
const gap = theme.space.md;      // 12

export function Dialogue(props: {
  speaker: string;
  lines: string[];
  choices?: string[];
  selected?: number;
  hint: string;
}): IrNode {
  const column: IrNode[] = [
    box('SpeakerPill', {
      direction: 'row', spacing: 0, padding: [14, 4],
      size: 'fixed', cross: 'start',
      background: theme.color.panelAlt, radius: 3, stroke: 1,
      children: [text('Speaker', props.speaker, { size: theme.type.speaker, color: theme.color.accent, align: 'start', wrap: false, lineHeight: 1.45 })],
    }),
    text('Body', props.lines.join(' '), { size: theme.type.body, color: theme.color.text, align: 'start', wrap: true, lineHeight: 1.65 }),
  ];

  if (props.choices && props.choices.length) {
    column.push(
      box('Choices', {
        direction: 'column', spacing: 8, padding: [0, 0],
        size: 'fixed', cross: 'stretch',
        children: props.choices.map((item, index) =>
          box(`ChoiceRow${index + 1}`, {
            direction: 'row', spacing: 14, padding: [14, 0],
            size: 'fixed', cross: 'stretch', height: 38,
            // The design's selected row: parchment fill and a gold rule.
            background: index + 1 === props.selected ? theme.color.panelAlt : undefined,
            ...(index + 1 === props.selected ? { radius: 4, stroke: 1 } : {}),
            children: [
              text(`Mark${index + 1}`, `${index + 1}.`, {
                size: theme.type.choice,
                color: index + 1 === props.selected ? theme.color.accent : theme.color.muted,
                align: 'start', wrap: false, lineHeight: 1.45,
              }),
              text(`Choice${index + 1}`, item, {
                size: theme.type.choice,
                color: index + 1 === props.selected ? theme.color.text : theme.color.muted,
                align: 'start', wrap: true, lineHeight: 1.45,
              }),
            ],
          }),
        ),
      }),
    );
  }

  const hint = text('Hint', props.hint, { size: theme.type.hint, color: theme.color.muted, align: 'end', wrap: false, lineHeight: 1.45 });
  (hint as any).overlay = { hAlign: 'end', vAlign: 'end', padding: [pad, 10] };

  const panel = box('Panel', {
    direction: 'row', spacing: gap, padding: [pad, pad],
    size: 'fixed', cross: 'stretch',
    background: theme.color.panel, radius: theme.shape.radius, stroke: 1,
    accentBar: theme.shape.accentBar, accentColor: theme.color.accent,
    children: [
      image('Portrait', { width: theme.shape.portrait, height: theme.shape.portrait, background: theme.color.panelAlt, stroke: 1 }),
      box('Text', {
        direction: 'column', spacing: 10, padding: [0, 0],
        size: 'fill', cross: 'stretch',
        children: column,
      }),
      hint as IrNode,
    ],
  });

  return frame('Dialogue', {
    anchor: 'bottom-center',
    width: theme.frame.width - 2 * 64,
    marginX: 64,
    marginBottom: 48,
    children: [panel],
  });
}
