# LiveBoard

マルチプレイ中に、全員の順位表を出す相方mod。
QBeatSaberPlus の Multiplayer+ は、プレイ中は自分の順位と差しか出ない。
ロビーの左にある全員の表を、プレイ中にも出したい。そのためのmod。

対象: Beat Saber 1.40.8_7379 (Quest単体)

## 今の状態: フェーズ1 (画面には出さない)

- マルチの曲の間だけ、ゲームの順位表 (`MultiplayerScoreProvider`) を読み取る
- 1秒に1回、全員の「順位・名前・スコア」をファイルに書き出す
  - `/sdcard/ModData/com.beatgames.beatsaber/Mods/liveboard/standings.txt`
- 画面に何も出さないので、失敗してもゲームは普通に遊べる

## ソスにやってもらうこと (フェーズ1のテスト)

1. このmodの `.qmod` を MBF で入れる (BeatSaberPlus は今のままでいい)
2. 友達とマルチで1曲遊ぶ
3. `standings.txt` を開いて、中身を送る

成功の判定: ファイルに全員の名前と、曲の途中で増えていくスコアが書かれていればOK。

## フェーズ2 (次)

取れたデータを使って、BSML の FloatingScreen で左側に小さな表を出す。

## ビルドの仕組み

HelloSos と同じ、GitHub Actions のクラウド組み立て。
コードを push すると `LiveBoard.qmod` が自動で作られる。

## 正直な注意書き

- フックの書き方やファイルの場所は、初回ビルドと実機テストで確かめる前提の初版だよ。
  失敗したらログを見て直す (HelloSos のときと同じやり方)。
- 計画の詳しい話は `../files/PLAN.md` を見てね。
