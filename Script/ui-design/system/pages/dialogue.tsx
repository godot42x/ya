import { h, Fragment, type Node } from '../../runtime';
import { Frame, Dialogue } from '../../components';
import { dialogueScreens } from '../screens/dialogue';

export function sections(): Node {
  return (
    <Fragment>
      <header class="page-head">
        <h1>Dialogue</h1>
        <p class="lede">对话框：名牌、正文、选项、提示。三态共用一块面板，高度随之变化。</p>
      </header>

      <section class="unit">
        <h2>States</h2>
        <p class="unit-note">同一块面板在三种内容下的形状；比较时看块高是否跟着内容走。</p>
        <div class="row row-3">
          {dialogueScreens.map((screen) => (
            <Frame title={'state: ' + screen.state}><Dialogue {...screen.props} /></Frame>
          ))}
        </div>
      </section>

      <section class="unit">
        <h2>Notes</h2>
        <ul class="notes">
          <li>强调色只有一处：左侧 3px 竖条。选项选中态复用它，不新增颜色。</li>
          <li>正文 #2f2719 在 #fbf6ec 上对比度 9.9:1；提示 #8b7f68 是 3.4:1，仅用于非关键信息。</li>
          <li>未覆盖：按钮九宫格仍是 Kenney 亮色包，等资产决定后再出稿。</li>
        </ul>
      </section>
    </Fragment>
  );
}
