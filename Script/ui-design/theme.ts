// Project theme: the one place colours, type and metrics are written.
//
// A design page must not contain a literal colour. If a value is needed that the
// theme does not have, add it here first -- that is what keeps every page of the
// system looking like the same product.
export const theme = {
  scheme: 'daylight-rpg',
  color: {
    page: '#f4f2ee',
    pageInk: '#3a3428',
    pageMuted: '#8b8377',
    rule: '#ddd6c8',
    canvas: '#efe7d8',
    canvasAlt: '#e6dcc8',
    panel: '#fbf6ec',
    panelAlt: '#f3ebdc',
    stroke: '#c3b193',
    accent: '#9a6b2f',
    text: '#2f2719',
    muted: '#8b7f68',
    danger: '#a8503c',
  },
  type: {
    pageTitle: 18,
    section: 12,
    caption: 11,
    title: 26,
    speaker: 20,
    body: 18,
    choice: 17,
    hint: 13,
  },
  shape: { radius: 6, stroke: 2, accentBar: 3, portrait: 104 },
  space: { xs: 4, sm: 8, md: 12, lg: 20, xl: 32 },
  frame: { width: 1280, height: 720 },
};

export type Theme = typeof theme;
