[简体中文](release-upload.md) | [English](release-upload.en.md) | [日本語](release-upload.ja.md)

> 機械翻訳を含む場合があります。内容が異なる場合は[中国語原版](release-upload.md)を参照してください。

# v1.3.0 Skydive の起動を修正し、エラー通知を追加

[![クイックスタート：初めての方へ](https://img.shields.io/badge/%E5%88%9D%E3%82%81%E3%81%A6%E3%81%AE%E6%96%B9-%E3%82%AF%E3%82%A4%E3%83%83%E3%82%AF%E3%82%B9%E3%82%BF%E3%83%BC%E3%83%88-11775B?style=for-the-badge)](https://github.com/EthenGod/ChatGPT-Proxy-Launcher/blob/v1.3.0/README.ja.md#%E3%82%AF%E3%82%A4%E3%83%83%E3%82%AF%E3%82%B9%E3%82%BF%E3%83%BC%E3%83%88) [![Windows x64 設定ツールをダウンロード](https://img.shields.io/badge/Windows%20x64-Download%20ChatGPTLauncherSetup.exe-2563EB?style=for-the-badge)](https://github.com/EthenGod/ChatGPT-Proxy-Launcher/releases/download/v1.3.0/ChatGPTLauncherSetup.exe)

**初めての方は[クイックスタート](https://github.com/EthenGod/ChatGPT-Proxy-Launcher/blob/v1.3.0/README.ja.md#%E3%82%AF%E3%82%A4%E3%83%83%E3%82%AF%E3%82%B9%E3%82%BF%E3%83%BC%E3%83%88)をご覧ください。** PowerShell の 1 行コマンドは、既定で最新の正式版をダウンロードして設定ツールを開きます。ガイドには手動ダウンロードと初回設定の手順もあります。

**旧版から更新する場合**は、新しい設定ツールを開き、**変更を保存** を押してください。[v1.3.0 の設定ツールをダウンロード](https://github.com/EthenGod/ChatGPT-Proxy-Launcher/releases/download/v1.3.0/ChatGPTLauncherSetup.exe)

**Codex の環境変数に適用** をオンにしている方は、先に ChatGPT と Codex での作業を保存してください。設定を保存すると、設定ツールが ChatGPT の終了を試みます。

## ✨ 更新内容

- 起動に失敗したときは Windows の通知をクリックすると、原因、対処方法、エラーコードを確認できます。複数の追加プログラムのエラーもまとめて表示します。
- **詳細設定** で Windows の実行エイリアスが使えない場合の動作を選べます。アプリ ID での起動、直接起動、起動の中止に対応します。
- 同じエラーが繰り返される場合は[ローカルログ](https://github.com/EthenGod/ChatGPT-Proxy-Launcher/blob/v1.3.0/README.ja.md#クイックスタート)を有効にできます。既定ではオフです。

## 🛠️ 修正内容

- ランチャーから ChatGPT を起動すると Windows のパッケージ ID が失われ、Skydive が開けなくなる問題を修正しました。
- アプリ ID で既存のウィンドウを開いたときに追加プログラムが二重起動しないようにしました。正常なショートカットの確認処理も軽くしました。

## ⚠️ 既知の問題

- サイレント起動は引き続き利用できません。起動時に ChatGPT のメインウィンドウが表示される場合があります。
- アプリ ID で起動するとクラウド Codex のプロキシが適用されない場合があります。ChatGPT.exe を直接起動すると Skydive が使えない場合があります。
