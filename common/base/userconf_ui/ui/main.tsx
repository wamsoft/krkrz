// 本体の小さな画面 (エンジン設定など) の UI。
// 何をどこにどの色で置くかは C++ (common/base/UserConfigScreen.cpp) が決めて届けるので、ここは届いた箱と文字を
// 描くだけにする。座標は物理 px。文字の大きさは C++ の文字の口が表示倍率を掛けるので、クラスは 100% のもの。
// クラス名はコンパイル時に文字列リテラルから拾われる。つなげて作らず、全体をリテラルで書く
import { createSignal, Index, Show } from "solid-js";
import { mount } from "@pocketjs/framework/solid";
import { Text, View } from "@pocketjs/framework/solid/components";
import { connectOverlay } from "@pocketjs/framework/overlay-host";

/** s: 0 = 12px, 1 = 14px, 2 = 16px */
type Item = {
  x: number; y: number; w: number; h: number;
  bg?: string; r?: number; bc?: string; bw?: number;   // 箱: 色・角の丸み・枠
  t?: string; c?: string; s?: number; b?: boolean;     // 文字
};
/** 中身を切り取る箱。中の座標はこの箱の左上から */
type Group = { x: number; y: number; w: number; h: number; items: Item[] };
type State = { w: number; h: number; bg: string; groups: Group[] };

const initial: State = { w: 1, h: 1, bg: "#000000", groups: [] };
const [s, setS] = createSignal<State>(initial);

const textClass = (i: Item) =>
  i.s === 2 ? (i.b ? "text-base font-bold" : "text-base")
    : i.s === 0 ? (i.b ? "text-xs font-bold" : "text-xs")
      : (i.b ? "text-sm font-bold" : "text-sm");

function Piece(props: { i: Item }) {
  const i = () => props.i;
  return (
    <View class="absolute overflow-hidden" style={{
      insetL: i().x, insetT: i().y, width: i().w, height: i().h,
      bgColor: i().bg ?? "#00000000", radius: i().r ?? 0,
      borderWidth: i().bw ?? 0, borderColor: i().bc ?? "#00000000",
    }}>
      <Show when={i().t}>
        <View class="absolute flex-row" style={{ insetL: 0, insetT: 0 }}>
          <Text class={textClass(i())} style={{ textColor: i().c ?? "#000000" }}>{i().t ?? ""}</Text>
        </View>
      </Show>
    </View>
  );
}

/** 新しい値のうち、前と同じ所は前の値をそのまま使う (Index は同じ値なら描き直さない) */
function reuse(a: any, b: any): any {
  if (a === b || !a || !b || typeof a !== "object" || typeof b !== "object") return b;
  let same = true;
  if (Array.isArray(b)) {
    if (!Array.isArray(a)) return b;
    same = a.length === b.length;
    for (let i = 0; i < b.length; i++) {
      if (i < a.length) b[i] = reuse(a[i], b[i]);
      if (b[i] !== a[i]) same = false;
    }
    return same ? a : b;
  }
  let n = 0;
  for (const k in b) {
    n++;
    b[k] = reuse(a[k], b[k]);
    if (b[k] !== a[k]) same = false;
  }
  if (same) for (const _ in a) n--;
  return same && n === 0 ? a : b;
}

function App() {
  connectOverlay<State, never>((v) => setS((old) => reuse(old, { ...initial, ...v })));
  return (
    <View class="absolute left-0 top-0 overflow-hidden" style={{ width: s().w, height: s().h, bgColor: s().bg }}>
      <Index each={s().groups}>
        {(g) => (
          <View class="absolute overflow-hidden" style={{ insetL: g().x, insetT: g().y, width: g().w, height: g().h }}>
            <Index each={g().items}>{(i) => <Piece i={i()} />}</Index>
          </View>
        )}
      </Index>
    </View>
  );
}

mount(() => <App />);
