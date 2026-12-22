# vcpkg overlay ports

osx プリセット (`x64-osx` / `arm64-osx`) だけが `VCPKG_OVERLAY_PORTS` でここを読む。
Windows / Linux / その他のプリセットには影響しない。

| port | 上流との違い |
|---|---|
| `libtomcrypt` | macOS で triplet のアーキテクチャ (`VCPKG_OSX_ARCHITECTURES`) を `-arch` として CFLAGS / LDFLAGS へ渡す。上流はプレーンな make に CFLAGS だけを渡すので、ホストと違うアーキテクチャ (Intel の Mac での `arm64-osx` 等) で作れない。上流 1.18.2 port-version 3 を元に port-version 4 とした |

上流の port が直ったら、ここのコピーを消してプリセットの `VCPKG_OVERLAY_PORTS` を外す。
