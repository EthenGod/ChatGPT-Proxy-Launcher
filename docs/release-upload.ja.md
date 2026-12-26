[简体中文](release-upload.md) | [English](release-upload.en.md) | [日本語](release-upload.ja.md)

> 機械翻訳を含む場合があります。内容が異なる場合は[中国語原版](release-upload.md)を参照してください。

[![クイックスタート：初めての方へ](https://img.shields.io/badge/%E5%88%9D%E3%82%81%E3%81%A6%E3%81%AE%E6%96%B9-%E3%82%AF%E3%82%A4%E3%83%83%E3%82%AF%E3%82%B9%E3%82%BF%E3%83%BC%E3%83%88-11775B?style=for-the-badge)](https://github.com/EthenGod/ChatGPT-Proxy-Launcher/blob/v1.5.0/README.ja.md#%E3%82%AF%E3%82%A4%E3%83%83%E3%82%AF%E3%82%B9%E3%82%BF%E3%83%BC%E3%83%88) [![Windows x64 設定ツールをダウンロード](https://img.shields.io/badge/Windows%20x64-Download%20ChatGPTLauncherSetup.exe-2563EB?style=for-the-badge)](https://github.com/EthenGod/ChatGPT-Proxy-Launcher/releases/download/v1.5.0/ChatGPTLauncherSetup.exe)

**初めての方は[クイックスタート](https://github.com/EthenGod/ChatGPT-Proxy-Launcher/blob/v1.5.0/README.ja.md#%E3%82%AF%E3%82%A4%E3%83%83%E3%82%AF%E3%82%B9%E3%82%BF%E3%83%BC%E3%83%88)をご覧ください。** PowerShell の 1 行コマンドは、既定で最新の正式版をダウンロードして設定ツールを開きます。ガイドには手動ダウンロードと初回設定の手順もあります。

**旧版から更新する場合**は、新しい設定ツールを開き、**変更を保存** を押してください。[v1.5.0 の設定ツールをダウンロード](https://github.com/EthenGod/ChatGPT-Proxy-Launcher/releases/download/v1.5.0/ChatGPTLauncherSetup.exe)

**Codex の環境変数に適用** をオンにしている方は、先に ChatGPT と Codex での作業を保存してください。設定を保存すると、設定ツールが ChatGPT の終了を試みます。

## ✨ 更新内容

- 設定ツールを開くと更新を確認します。正式版のみを対象にするか、テスト版も含めるかを選べます。ダブルクリックで開いた場合は GitHub から新版をダウンロードできます。PowerShell から開いた場合は、新しいコマンドをコピーし、設定ツールを閉じてから実行してください。
- インストール済みのランチャーだけが古い場合は、**今すぐ更新** を押してください。未保存の設定は画面に残ります。
- インストール時とアップグレード時に **ランチャーの更新確認** が追加されます。既定では、前回の確認から 24 時間経過後の最初の起動時に、重要な更新だけを通知します。重要な修正を見逃した場合は最新の正式版を案内します。**詳細設定 → 追加プログラム** で間隔の変更や無効化ができます。
- 追加プログラムは依存関係と優先度に従って起動します。詳細画面で説明を確認し、対応する設定を変更できます。ChatRoute だけを再起動することもできます。
- 追加プログラムの詳細に検証の根拠が表示されます。既定では GitHub と照合します。他の管理者が署名した一覧を使う場合は、ミラーや独自の HTTPS サーバーを選べます。
- ChatGPT デスクトップアプリの更新後に、以前有効にした Codex、ローカル MCP、Meetings Python のプロキシ設定の復元を試みます。

## ⚠️ ChatRoute を使う場合

同梱の ChatRoute 0.5.0 は起動規則が変わったため、現在は **規格対応** と表示されます。WinDivert 2.2 が起動済みである必要があります。転送プロセスを新しく起動するたびに管理者の承認が必要です。
