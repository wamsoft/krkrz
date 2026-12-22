import { defineHostConfig } from "@pocketjs/framework/host-config";

// 論理画面は契約の最大の大きさ。使うのは左上の窓の大きさ分だけ (状態で届く)
export default defineHostConfig({
  host: "../host/pocket.host.json",
  app: {
    id: "jp.kirikiri.krkrz.userconf",
    title: "krkrz userconf",
    version: "0.1.0",
    entry: "main.tsx",
    output: "userconf",
    framework: "solid",
    viewport: { fixed: { logical: [3840, 2160], presentation: "native" } },
    features: ["text.glyphs.baked", "input.buttons"],
  },
});
