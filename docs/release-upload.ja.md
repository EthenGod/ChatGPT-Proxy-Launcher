[简体中文](release-upload.md) | [English](release-upload.en.md) | [日本語](release-upload.ja.md)

> 機械翻訳を含む場合があります。内容が異なる場合は[中国語原版](release-upload.md)を参照してください。

[![クイックスタート：初めての方へ](https://img.shields.io/badge/%E5%88%9D%E3%82%81%E3%81%A6%E3%81%AE%E6%96%B9-%E3%82%AF%E3%82%A4%E3%83%83%E3%82%AF%E3%82%B9%E3%82%BF%E3%83%BC%E3%83%88-11775B?style=for-the-badge)](https://github.com/EthenGod/ChatGPT-Proxy-Launcher/blob/v1.5.1/README.ja.md#%E3%82%AF%E3%82%A4%E3%83%83%E3%82%AF%E3%82%B9%E3%82%BF%E3%83%BC%E3%83%88) [![Windows x64 設定ツールをダウンロード](https://img.shields.io/badge/Windows%20x64-Download%20ChatGPTLauncherSetup.exe-2563EB?style=for-the-badge)](https://github.com/EthenGod/ChatGPT-Proxy-Launcher/releases/download/v1.5.1/ChatGPTLauncherSetup.exe)

**初めての方は[クイックスタート](https://github.com/EthenGod/ChatGPT-Proxy-Launcher/blob/v1.5.1/README.ja.md#%E3%82%AF%E3%82%A4%E3%83%83%E3%82%AF%E3%82%B9%E3%82%BF%E3%83%BC%E3%83%88)をご覧ください。** PowerShell の 1 行コマンドは、既定で最新の正式版をダウンロードして設定ツールを開きます。ガイドには手動ダウンロードと初回設定の手順もあります。

**旧版から更新する場合**は、新しい設定ツールを開き、**変更を保存** を押してください。[v1.5.1 の設定ツールをダウンロード](https://github.com/EthenGod/ChatGPT-Proxy-Launcher/releases/download/v1.5.1/ChatGPTLauncherSetup.exe)

**Codex の環境変数に適用** をオンにしている方は、先に ChatGPT と Codex での作業を保存してください。設定を保存すると、設定ツールが ChatGPT の終了を試みます。

## 📌 重要な更新

**次のバージョンが公開される前に v1.5.1 に更新してください。** v1.5.0 の自動更新チェックに必要なファイルは、次のバージョンから添付されません。通知を見逃した場合は、[GitHub のリリースページ](https://github.com/EthenGod/ChatGPT-Proxy-Launcher/releases/latest) から最新の設定ツールをダウンロードできます。

## ✨ 変更点

- 設定ツールとランチャーは、更新情報ファイルを別途ダウンロードせずに次回以降のバージョンを確認できます。
- ブランチを指定したときの更新チェックが速くなりました。リリースタグが示すコミットとブランチ上で確認したコミットが異なる場合、そのバージョンは案内しません。
- 通信中に追加プログラムのファイルが差し替えられた場合や検証キャッシュが消去された場合は、古い検証結果を破棄します。

## ⚠️ ChatRoute を使う場合

同梱の ChatRoute 0.5.0 は起動規則が変わったため、現在は **規格対応** と表示されます。WinDivert 2.2 が起動済みである必要があります。転送プロセスを新しく起動するたびに管理者の承認が必要です。
