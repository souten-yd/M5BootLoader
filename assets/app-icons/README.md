# アプリアイコン（assets/app-icons/）

ランチャーのホームに並ぶ 4 アプリ（companion・chaoshead・chaoswatch・splashbox）のアイコン一式。
`icons.json` が 4 アプリ分の出典（ここから SD の `app.json` や目録へ載せて使う。ランチャー自身はこの JSON を直接読まない）、`preview.png` が両機種での見え方の見本。

## 各アイコンの意図と採用色

| id | 名前 | 意図 | 採用色 |
|---|---|---|---|
| companion | コンパニオン | ControlDeck につなぐ相棒。アンテナを立て、画面の顔に目を光らせた小さなロボット | `#5C8FD6` |
| chaoshead | ChaosHead | 釣り上がった眉と光る二つの目を持ち、下に二本の突起を出した不気味な仮面の頭 | `#883818` |
| chaoswatch | ChaosWatch | 目盛りと針を描いた時計の文字盤。下の三つの四角はバンド | `#E08A2C` |
| splashbox | SplashBox | 箱の両壁の間へ落ちる一滴と、下に溜まる水 | `#26A69A` |

どの絵も背景は採用色を暗くした一色。companion・chaoswatch・splashbox の絵は採用色 1 色のみで、chaoshead だけ採用色を基調にした明暗 6 色で描いている。
32×32 は StopWatch で円に、CoreS3 で角丸に切り抜かれるので、大事な部分は中央の円に収めてある（[docs/app-guide.md](../../docs/app-guide.md) 5.1）。

## ファイル一覧

| ファイル | 中身 |
|---|---|
| `icons.json` | 4 アプリ分の `"name"`・`"color"`・`"icon"`。`icon` は下の形式の base64 |
| `preview.png` | 見本 640×360。上段 = 128px 元絵を StopWatch 風の円で切り抜いたもの、下段 = 同じ絵を CoreS3 風の 56px 角丸（半径 56×0.24。`src/draw.h` の `tileShape` と同じ式）で切り抜いたものを 4 列に並べる |
| `<id>/icon.png` | 32×32 の本体用（base64 の元） |
| `<id>/icon-128.png` | 128px の元絵（見本の両段の元） |

見本のラベルは Pillow の組み込みフォントのみ（外部フォントは取らない）。組み込みフォントは日本語のグリフを持たないため英字表記。

## base64 の形式

[docs/app-guide.md](../../docs/app-guide.md) 5.1 と同じ:
**32×32 画素・RGB565・リトルエンディアン・左上から行ごと・2048 バイトを base64**（2732 文字）。
4 つとも base64 をデコードすると 2048 バイトへ戻ることを確認済み。
作る一行（同 5.1 より、`<id>/icon.png` を指定）:

```sh
python3 -c "import base64,struct,sys;from PIL import Image;print(base64.b64encode(b''.join(struct.pack('<H',((r&0xF8)<<8)|((g&0xFC)<<3)|(b>>3)) for r,g,b in Image.open(sys.argv[1]).convert('RGB').resize((32,32)).getdata())).decode())" icon.png
```

## 見本

`assets/app-icons/preview.png`

実機は 32×32 の `icon` を拡大して出すため、見本は元絵（`icon-128.png`）からの見え方の模写であり、実機の画素そのものではない。
