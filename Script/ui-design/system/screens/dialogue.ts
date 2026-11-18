// One description of the dialogue screen: the page draws it, the adapter compiles it.
export type DialogueProps = {
  speaker: string;
  lines: string[];
  choices?: string[];
  selected?: number;
  hint: string;
};

export type DialogueScreen = { state: string; note: string; props: DialogueProps };

export const dialogueScreens: DialogueScreen[] = [
  {
    state: 'default',
    note: '两行对白，无选项；面板高度由内容决定',
    props: {
      speaker: 'Warden',
      lines: ['The eastern gate will not hold past dusk.', 'Say what you will, and say it quickly.'],
      hint: 'Space · continue',
    },
  },
  {
    state: 'choices',
    note: '三选项，第二项选中；选中态只改描边与底色',
    props: {
      speaker: 'Warden',
      lines: ['The eastern gate will not hold past dusk.'],
      choices: ['Send the militia. The town can spare them.', 'Seal the gate and fall back to the keep.', 'Ask what he is not telling me.'],
      selected: 2,
      hint: '↑↓ · Enter · choose',
    },
  },
  {
    state: 'narration',
    note: '旁白不带选项，说话人不同但版式不变',
    props: {
      speaker: 'Narrator',
      lines: ['Rain had been falling since the first bell.', 'By nightfall the road to the keep was gone.'],
      hint: 'Space · continue',
    },
  },
];
