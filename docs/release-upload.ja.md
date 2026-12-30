[简体中文](release-upload.md) | [English](release-upload.en.md) | [日本語](release-upload.ja.md)

> 機械翻訳を含む場合があります。内容が異なる場合は[中国語原版](release-upload.md)を参照してください。

[![クイックスタート](https://img.shields.io/badge/%E3%82%AF%E3%82%A4%E3%83%83%E3%82%AF%E3%82%B9%E3%82%BF%E3%83%BC%E3%83%88-11775B?style=for-the-badge)](https://github.com/EthenGod/ChatGPT-Proxy-Launcher/blob/v1.5.5/README.ja.md#%E3%82%AF%E3%82%A4%E3%83%83%E3%82%AF%E3%82%B9%E3%82%BF%E3%83%BC%E3%83%88) [![Windows x64 手動ダウンロード ChatGPTLauncherSetup.exe](https://img.shields.io/badge/Windows%20x64-%E6%89%8B%E5%8B%95%E3%83%80%E3%82%A6%E3%83%B3%E3%83%AD%E3%83%BC%E3%83%89%20ChatGPTLauncherSetup.exe-2563EB?style=for-the-badge)](https://github.com/EthenGod/ChatGPT-Proxy-Launcher/releases/download/v1.5.5/ChatGPTLauncherSetup.exe)

**初めての方は[クイックスタート](https://github.com/EthenGod/ChatGPT-Proxy-Launcher/blob/v1.5.5/README.ja.md#%E3%82%AF%E3%82%A4%E3%83%83%E3%82%AF%E3%82%B9%E3%82%BF%E3%83%BC%E3%83%88)をご覧ください。**

Windows で **PowerShell** を検索して開き、次のコマンドを貼り付けて **Enter** キーを押してください。

```powershell
irm https://raw.githubusercontent.com/EthenGod/ChatGPT-Proxy-Launcher/master/setup.ps1 | iex
```

エラーが出た場合は、現在のネットワークから GitHub に接続できないか、同じプロキシからのアクセスが多く、GitHub が一時的にリクエストを制限している可能性があります。

## ✨ 変更点

- タスクバーのショートカットに変更がなければ、次回の起動時はアイコンの再確認を省きます。
- 追加プログラムが多い場合に、起動順序と依存関係の確認に使うメモリを減らしました。
- ChatRoute は通信量が減ると余分なメモリを解放します。待機中に CPU を動かす回数も減らしました。

## 🛠️ 修正内容

- 起動結果の通知が遅れたり、一時的に読み取れなかったりしたときに、同じ追加プログラムが重複して起動する問題を修正しました。
- バックグラウンドの更新確認でローカルファイルの読み込みが止まった場合、タイムアウトすると自動で終了します。

## ⚠️ ChatRoute を使う場合

同梱の ChatRoute 0.5.2 は現在 **規格対応** と表示されます。WinDivert 2.2 が起動済みである必要があります。転送プロセスを新しく起動するたびに管理者の承認が必要です。
