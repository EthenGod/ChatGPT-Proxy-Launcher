[简体中文](release-upload.md) | [English](release-upload.en.md) | [日本語](release-upload.ja.md)

> 機械翻訳を含む場合があります。内容が異なる場合は[中国語原版](release-upload.md)を参照してください。

# v1.4.0 ChatRoute と追加プログラムの管理

[![クイックスタート：初めての方へ](https://img.shields.io/badge/%E5%88%9D%E3%82%81%E3%81%A6%E3%81%AE%E6%96%B9-%E3%82%AF%E3%82%A4%E3%83%83%E3%82%AF%E3%82%B9%E3%82%BF%E3%83%BC%E3%83%88-11775B?style=for-the-badge)](https://github.com/EthenGod/ChatGPT-Proxy-Launcher/blob/v1.4.0/README.ja.md#%E3%82%AF%E3%82%A4%E3%83%83%E3%82%AF%E3%82%B9%E3%82%BF%E3%83%BC%E3%83%88) [![Windows x64 設定ツールをダウンロード](https://img.shields.io/badge/Windows%20x64-Download%20ChatGPTLauncherSetup.exe-2563EB?style=for-the-badge)](https://github.com/EthenGod/ChatGPT-Proxy-Launcher/releases/download/v1.4.0/ChatGPTLauncherSetup.exe)

**初めての方は[クイックスタート](https://github.com/EthenGod/ChatGPT-Proxy-Launcher/blob/v1.4.0/README.ja.md#%E3%82%AF%E3%82%A4%E3%83%83%E3%82%AF%E3%82%B9%E3%82%BF%E3%83%BC%E3%83%88)をご覧ください。** PowerShell の 1 行コマンドは、既定で最新の正式版をダウンロードして設定ツールを開きます。ガイドには手動ダウンロードと初回設定の手順もあります。

**旧版から更新する場合**は、新しい設定ツールを開き、**変更を保存** を押してください。[v1.4.0 の設定ツールをダウンロード](https://github.com/EthenGod/ChatGPT-Proxy-Launcher/releases/download/v1.4.0/ChatGPTLauncherSetup.exe)

**Codex の環境変数に適用** をオンにしている方は、先に ChatGPT と Codex での作業を保存してください。設定を保存すると、設定ツールが ChatGPT の終了を試みます。

## ✨ 更新内容

- Skydive や Meetings が開いても接続できないときは、**プロキシ → ChatRoute を追加** から個別にプロキシを設定できます。既定では一部の HTTPS 接続のみを転送します。音声と QUIC の転送は個別に有効にできます。
- **詳細設定 → 追加プログラム** で、プログラムごとに起動を一時停止、再開できます。詳細情報がある場合は、バージョン、開発者、問い合わせ先を確認できます。
- 一覧に規格への対応状況と検証状況を表示します。本版に同梱の ChatRoute 0.4.0 は **規格対応** と表示されます。

## ⚠️ ChatRoute を使う前に

- 任意で有効にできる試験機能です。起動済みの WinDivert 2.2 と、認証不要のローカル SOCKS5 または混合ポートが必要です。ChatRoute の起動時に管理者権限を求められます。設定ツールはドライバーのインストールやシステムプロキシの変更を行いません。
- ChatRoute の準備ができてから Skydive を開くか、Meetings を再読み込みしてください。非対応の端末では、プロキシを使っても Meetings を有効にできません。[プロキシの適用範囲](https://github.com/EthenGod/ChatGPT-Proxy-Launcher/blob/v1.4.0/docs/proxy-coverage.ja.md)
