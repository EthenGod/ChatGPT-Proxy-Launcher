// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "../src/NoticeLog.h"
#include <algorithm>

namespace catalog {
using namespace notice;
inline constexpr PCWSTR stages[]={L"查找应用",L"启动应用",L"核对激活结果",L"附加程序调度",L"保存结果",L"启动器选项"};
inline constexpr PCWSTR sources[]={L"调度状态",L"附加程序调度",L"普通启动目录",L"扩展清单与注册",L"文件与数据校验",L"扩展回执"};
inline bool Valid(const Row& row) {
    for (std::wstring_view s : {row.problem,row.cause,row.fix,std::wstring_view(row.meaning)})
        if (s.empty() || s==L"[missing translation]") return false;
    return true;
}
inline bool CheckRules() {
    for (const auto& rule : StageErrors) {
        Report report{rule.stage,rule.code ? rule.code : MAXDWORD,0,{}};
        if (std::string_view(Problem(report))!=rule.topic || !Valid(Describe(rule.topic))) return false;
    }
    for (const auto& rule : ItemErrors) {
        Failure item{L"Tool",L"failed",std::wstring(rule.code)};
        if (rule.origin==Origin::Status) { item.status=item.code; item.code=L"-"; }
        if (item.code.back()==L'N') { item.code.pop_back(); item.code+=L"12"; }
        if (item.code==L"*") item.code=L"custom-code";
        if (&MatchFailure(item)!=&rule) return false;
        const auto view=Present({Stage::Chain,0,1,{item}});
        if (view.rows.size()!=1 || !Valid(view.rows.front())) return false;
        if (rule.meaning && view.rows.front().meaning!=l10n::Text(rule.meaning)) return false;
    }
    return true;
}
inline PCWSTR NativeCode(DWORD code) {
    switch (code) {
    case ERROR_INVALID_PARAMETER: return L"参数无效";
    case ERROR_HANDLE_DISK_FULL: case ERROR_DISK_FULL: return L"磁盘已满";
    case ERROR_FILE_NOT_FOUND: return L"找不到指定文件";
    case ERROR_PATH_NOT_FOUND: return L"找不到指定路径";
    case ERROR_ACCESS_DENIED: return L"拒绝访问";
    case ERROR_NOT_ENOUGH_MEMORY: return L"可用内存不足";
    case ERROR_INVALID_DATA: return L"数据无效";
    case ERROR_SHARING_VIOLATION: return L"其他进程正在占用文件";
    case ERROR_BAD_EXE_FORMAT: return L"可执行文件格式无效";
    case ERROR_NOT_FOUND: return L"找不到指定项";
    case ERROR_GEN_FAILURE: return L"一般性故障";
    case APPMODEL_ERROR_NO_PACKAGE: return L"没有可用的应用包标识";
    default: return nullptr;
    }
}
inline std::string Markdown() {
    std::wstring out=LR"(# 启动和通知错误码

先看错误来自哪里，再按 Ctrl + F 查错误码。相同数字在不同阶段的处理办法可能不同。

1. 如果 ChatGPT 已经打开，先看哪个附加程序没有运行。不要反复启动整组程序。
2. 如果只有一个附加程序报错，先单独打开它。查看它自己的提示。
3. 如果看到“结果保存失败”，先确认程序是否已经启动。保存失败不代表程序没打开。
4. 如果不熟悉扩展设置，先保留原文件。点“复制详情”，检查内容中的程序名，再交给扩展作者。

“扩展清单”是扩展自带的启动说明文件。“工作目录”是程序启动时使用的文件夹。“就绪”指程序已完成初始化并报告可以使用。

- [ChatGPT 与启动器](#chatgpt-与启动器) 按阶段查数字错误。
- [附加程序](#附加程序) 按状态或错误短码查启动和就绪问题。
- [配置与文件](#配置与文件) 查扩展清单、路径和 JSON 校验问题。
- [进程退出码](#进程退出码) 区分启动器、通知程序与任务自己的返回值。
- [通知与日志](#通知与日志) 查通知被关闭、点击无响应或看不到详情的原因。

## ChatGPT 与启动器

来源为启动器、Windows 包查询、进程创建或应用激活。系统有本地化说明时，详情页会显示系统返回的文本。表中的“其他”保留原始编号，含义按失败阶段概括。

)";
    auto table=[&] {
        out+=L"| 错误码来源 | 错误码 | 基本含义 | 错误解释 | 可能原因 | 解决方案 |\n"
             L"|---|---|---|---|---|---|\n";
    };
    auto append=[&](PCWSTR source,std::wstring_view code,const char* topic,PCWSTR meaning) {
        const auto row=Describe(topic);
        out.append(L"| ").append(source).append(L" | `").append(code).append(L"` | ");
        out.append(meaning ? meaning : row.meaning.c_str()).append(L" | ").append(row.problem)
            .append(L" | ").append(row.cause).append(L" | ").append(row.fix).append(L" |\n");
    };
    table();
    for (const auto& rule : StageErrors)
        append(stages[static_cast<unsigned>(rule.stage)],rule.code ? std::to_wstring(rule.code) : L"其他",
            rule.topic,NativeCode(rule.code));
    for (bool config : {false,true}) {
        if (config) out+=L"\n## 配置与文件\n\n检查当前扩展的清单、注册记录和覆盖设置。修正前先保留原文件。\n\n";
        else out+=LR"(
## 附加程序

`N` 代表十进制数字。`create-process-N` 的数字来自 Windows。`exit-code-N` 是任务自己返回的数字，含义要查该程序的文档。`*` 代表未收录的扩展错误。扩展可以自定义短码，同名短码的实际来源还需结合回执核实。

)";
        table();
        for (const auto& rule : ItemErrors) {
            if (config!=(rule.origin==Origin::Manifest || rule.origin==Origin::Input)) continue;
            append(sources[static_cast<unsigned>(rule.origin)],rule.code,rule.topic,
                rule.meaning ? l10n::Text(rule.meaning) : nullptr);
        }
    }
    out+=LR"(
## 进程退出码

这里只列失败结果。普通启动的系统错误、显式链式启动的退出码和通知程序的退出码要分开看。

| 错误码来源 | 错误码 | 基本含义 | 错误解释 | 可能原因 | 解决方案 |
|---|---|---|---|---|---|
| 显式链式启动 | `10` | 部分完成 | ChatGPT 已启动或已激活，附加程序未全部执行成功 | 已有实例、依赖未就绪或超时 | 核对结果中的状态，只补开尚未运行的程序 |
| 显式链式启动 | `20` | 请求无效 | 启动器无法接受本次请求 | 参数或结果路径不符合要求 | 按协议检查参数和新结果文件路径 |
| 显式链式启动 | `50` | 未确认新进程 | ChatGPT 启动失败，或 Windows 激活了已有窗口 | 启动入口不可用、进程已存在或无法核验 | 先看 ChatGPT 是否已经打开，再查结果中的 nativeError |
| 显式链式启动 | `70` | 结果不可用 | 结果写入或处理失败 | 目录权限、磁盘空间或资源不足 | 先确认程序是否已启动。检查磁盘空间，改用可写目录下的新文件名 |
| 通知程序 | `20` | 输入无效 | 命令或摘要校验失败 | 参数数量、格式、长度或版本不符 | 检查命令拼写，使用同次构建的启动器和通知程序 |
| 通知程序 | `50` | 操作未完成 | 无法接收通知点击、显示详情或完成日志操作 | 激活超时、记录未开启或文件不可写 | 点击无响应时先查通知设置。手动记录失败时，先确认已开启日志 |
| 通知程序 | `70` | 内部异常 | 通知处理提前结束 | 内存不足或其他运行异常 | 释放资源后使用预览参数检查窗口 |
| 通知程序 | `HRESULT` | Windows 组件调用失败 | 初始化或窗口创建失败 | 所需系统组件不可用 | 保留原始错误值，检查系统组件及应用版本 |

## 通知与日志

在日志中查 `event` 字段。下表中的代码表示通知处理到了哪一步。要找最初的启动错误，请查同一行的 `stage`、`error` 和 `items`。如果阶段是 `notice`，请回看前面时间相近的启动记录。

| 错误码来源 | 错误码 | 基本含义 | 错误解释 | 可能原因 | 解决方案 |
|---|---|---|---|---|---|
| 失败记录 | `record` | 单独记录 | 只保存收到的错误 | 调用了单独记录命令 | 不会显示通知。按同一行的错误码排查 |
| Windows 通知 | `toast-accepted` | 系统已接受发送请求 | 不能确认是否显示横幅 | 勿扰模式可能隐藏了横幅 | 打开通知中心，查找 ChatGPT Launcher |
| Windows 通知 | `registration-failed` | 无法登记通知入口 | 程序改为直接打开详情 | 当前账户没有写权限，或程序路径不可用 | 用配置器检查安装位置。若仍失败，请管理员检查当前账户权限 |
| Windows 通知 | `disabled` | 系统禁止通知 | 程序改为直接打开详情 | 通知开关已关或受设备策略限制 | 在 Windows 设置中打开“系统”下的“通知”，检查总开关和该应用的开关 |
| Windows 通知 | `send-failed` | 发送请求失败 | 程序改为直接打开详情 | Windows 通知服务暂时不可用 | 先看直接打开的详情。若反复发生，请保留 eventError 供排查 |
| 通知点击 | `activation-failed` | 未收到有效的点击信息 | 无法打开原通知对应的详情 | 点击超时，或程序更新后原入口失效 | 确认程序仍在原位置，检查是否有更新的通知 |
| 通知窗口 | `details-failed` | 详情窗口失败 | 无法完整显示错误 | 窗口初始化失败或系统资源不足 | 先看通知中心是否有简短说明。关闭占用内存较多的程序，再用预览检查窗口 |
| 通知窗口 | `summary-failed` | 简短说明也没发出 | 详情和备用通知均不可用 | 通知受限或系统服务异常 | 查前一条 details-failed 及原始启动记录，先解决启动错误 |
| 摘要校验 | `invalid-payload` | 摘要无效 | 为避免误报，程序拒绝显示 | 摘要损坏、字段超限或版本不匹配 | 用文件核对工具检查启动器和通知程序是否配套 |
| 通知程序 | `initialization-failed` | 无法准备通知或详情 | 处理过程提前中断 | 系统组件不可用或内存不足 | 保存工作，关闭占用内存较多的程序，再试预览。仍失败时请保留 eventError |

## 收不到通知时

- 先在通知中心查找 ChatGPT Launcher。勿扰模式可能只隐藏了横幅。
- 如果没有详情，请确认启动器旁有同次构建的通知程序。用[文件核对工具](../tools/verify-launcher.ps1)与可信的原配置器比对。文件不匹配时，不要运行待检查的程序。
- 如果打开详情失败，查看[失败记录](launcher-review.md#失败记录)。默认只在本机记录收到的失败摘要。已关闭记录的用户会保留原设置。
- 应用处于静默模式、只执行检查、输入的后台请求无效，或系统无法创建通知进程时，不会出现图形提示。

## 维护方式

[匹配规则](../src/NoticeErrors.h)和[中文文案](../locales/zh-CN.json)供通知窗口和本表共用。[通知测试](../tests/notice-tests.cpp)检查三种语言和本表内容。新增规则时同步其他内置语言。重新编译通知测试后，在仓库根目录用命令提示符运行 `work\notice-tests.exe --print-catalog > docs\notice-errors.md`，再运行 `work\notice-tests.exe "%CD%"` 核对。

另见[失败记录](launcher-review.md#失败记录)和[附加程序协议](companion-protocol-v1.md)。
)";
    return automation::Utf8(out);
}
} // namespace catalog
