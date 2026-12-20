[简体中文](release-upload.md) | [English](release-upload.en.md) | [日本語](release-upload.ja.md)

> 機械翻訳を含む場合があります。内容が異なる場合は[中国語原版](release-upload.md)を参照してください。

# v1.3.1 ローカル MCP と Meetings の Python 補助プログラム向けプロキシ設定

[![クイックスタート：初めての方へ](https://img.shields.io/badge/%E5%88%9D%E3%82%81%E3%81%A6%E3%81%AE%E6%96%B9-%E3%82%AF%E3%82%A4%E3%83%83%E3%82%AF%E3%82%B9%E3%82%BF%E3%83%BC%E3%83%88-11775B?style=for-the-badge)](https://github.com/EthenGod/ChatGPT-Proxy-Launcher/blob/v1.3.1/README.ja.md#%E3%82%AF%E3%82%A4%E3%83%83%E3%82%AF%E3%82%B9%E3%82%BF%E3%83%BC%E3%83%88) [![Windows x64 設定ツールをダウンロード](https://img.shields.io/badge/Windows%20x64-Download%20ChatGPTLauncherSetup.exe-2563EB?style=for-the-badge)](https://github.com/EthenGod/ChatGPT-Proxy-Launcher/releases/download/v1.3.1/ChatGPTLauncherSetup.exe)

**初めての方は[クイックスタート](https://github.com/EthenGod/ChatGPT-Proxy-Launcher/blob/v1.3.1/README.ja.md#%E3%82%AF%E3%82%A4%E3%83%83%E3%82%AF%E3%82%B9%E3%82%BF%E3%83%BC%E3%83%88)をご覧ください。** PowerShell の 1 行コマンドは、既定で最新の正式版をダウンロードして設定ツールを開きます。ガイドには手動ダウンロードと初回設定の手順もあります。

**旧版から更新する場合**は、新しい設定ツールを開き、**変更を保存** を押してください。[v1.3.1 の設定ツールをダウンロード](https://github.com/EthenGod/ChatGPT-Proxy-Launcher/releases/download/v1.3.1/ChatGPTLauncherSetup.exe)

**Codex の環境変数に適用** をオンにしている方は、先に ChatGPT と Codex での作業を保存してください。設定を保存すると、設定ツールが ChatGPT の終了を試みます。

## ✨ 更新内容

- **ローカル MCP でプロキシを使用** をオンにすると、対応するローカルツールに Codex のプロキシ環境変数を渡せます。信頼できるツールにのみ使用してください。
- **Meetings のプロキシ（Python のみ）** は個別に設定できます。HTTP を選び、**Codex の環境変数に適用** をオンにしてください。対象は会議一覧などを読み込む Python 補助プログラムです。Meetings 本体と録音の通信は変わりません。
- 初回の変更時に元の設定をバックアップします。各項目をオフにして保存すると元に戻せます。後からファイルが変更された場合は上書きしません。

## 🔄 v1.3.0 からの更新

Windows の実行エイリアスが使えない場合は、既定で起動を中止します。代替の起動方法を指定していない以前のショートカットにも適用されます。従来の動作を使うには **詳細設定** で **アプリ ID で起動** を選んで保存してください。

## ⚠️ 制限事項

- Meetings プラグインの更新後は設定を確認してください。サイドバーに問題があれば Meetings のプロキシをオフにして保存してください。Skydive の通信は変わりません。[プロキシの適用範囲](https://github.com/EthenGod/ChatGPT-Proxy-Launcher/blob/v1.3.1/docs/proxy-coverage.ja.md)
- プロキシが必要な場合、TUN をオフにしてアプリ ID で起動するとクラウド Codex の会話を読み込めない場合があります。サイレント起動時にもメインウィンドウが表示される場合があります。
