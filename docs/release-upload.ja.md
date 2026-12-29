[简体中文](release-upload.md) | [English](release-upload.en.md) | [日本語](release-upload.ja.md)

> 機械翻訳を含む場合があります。内容が異なる場合は[中国語原版](release-upload.md)を参照してください。

[![クイックスタート：初めての方へ](https://img.shields.io/badge/%E5%88%9D%E3%82%81%E3%81%A6%E3%81%AE%E6%96%B9-%E3%82%AF%E3%82%A4%E3%83%83%E3%82%AF%E3%82%B9%E3%82%BF%E3%83%BC%E3%83%88-11775B?style=for-the-badge)](https://github.com/EthenGod/ChatGPT-Proxy-Launcher/blob/v1.5.5/README.ja.md#%E3%82%AF%E3%82%A4%E3%83%83%E3%82%AF%E3%82%B9%E3%82%BF%E3%83%BC%E3%83%88) [![Windows x64 設定ツールをダウンロード](https://img.shields.io/badge/Windows%20x64-Download%20ChatGPTLauncherSetup.exe-2563EB?style=for-the-badge)](https://github.com/EthenGod/ChatGPT-Proxy-Launcher/releases/download/v1.5.5/ChatGPTLauncherSetup.exe)

**初めての方は[クイックスタート](https://github.com/EthenGod/ChatGPT-Proxy-Launcher/blob/v1.5.5/README.ja.md#%E3%82%AF%E3%82%A4%E3%83%83%E3%82%AF%E3%82%B9%E3%82%BF%E3%83%BC%E3%83%88)をご覧ください。** PowerShell の 1 行コマンドは、既定で最新の正式版をダウンロードして設定ツールを開きます。ガイドには手動ダウンロードと初回設定の手順もあります。

**旧版から更新する場合**は、[v1.5.5 の設定ツールをダウンロード](https://github.com/EthenGod/ChatGPT-Proxy-Launcher/releases/download/v1.5.5/ChatGPTLauncherSetup.exe)して開きます。矢印の右側のバージョンを確認して、**今すぐ更新** を押してください。未保存の入力内容はそのまま残ります。

v1.5.0 では今回の更新が通知されない場合があります。上のダウンロードボタンから手動で更新してください。

## ✨ 変更点

- タスクバーのショートカットに変更がなければ、次回の起動時はアイコンの再確認を省きます。
- 追加プログラムが多い場合に、起動順序と依存関係の確認に使うメモリを減らしました。
- ChatRoute は通信量が減ると余分なメモリを解放します。待機中に CPU を動かす回数も減らしました。

## 🛠️ 修正内容

- 起動結果の通知が遅れたり、一時的に読み取れなかったりしたときに、同じ追加プログラムが重複して起動する問題を修正しました。
- バックグラウンドの更新確認でローカルファイルの読み込みが止まった場合、タイムアウトすると自動で終了します。

## ⚠️ ChatRoute を使う場合

同梱の ChatRoute 0.5.2 は現在 **規格対応** と表示されます。WinDivert 2.2 が起動済みである必要があります。転送プロセスを新しく起動するたびに管理者の承認が必要です。
