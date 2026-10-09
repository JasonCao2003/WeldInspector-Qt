// 界面语言（Prompt §3.4 设置页 / §八 M7）。
//
// 源语言是**中文**：所有界面文案直接用中文写在 tr(...) 里，因此
// 「简体中文」不需要任何翻译文件 —— 它是恒等映射。只有繁体与英文
// 需要 .qm。
//
// ⚠️ 切换语言需要**重启**才完全生效。理由：
//   Qt 的运行时翻译要求每个控件在 LanguageChange 事件里调 retranslateUi()。
//   本项目的界面大量在**构造期**拼接字符串（表格表头、动态生成的按钮、
//   状态栏文案），要全部支持热切换等于给每个控件补一套刷新逻辑，
//   而收益是「少点一次重启」。工业软件里「改语言后重启」是通行做法，
//   这里选择把它做成**明确提示**而不是悄悄不生效。
//
// ⚠️ 找不到 .qm 时**不报错、不弹框**，只是界面保持中文。翻译文件缺失是
//    打包问题，不该让程序起不来。
#pragma once

#include <QString>
#include <QStringList>

class QCoreApplication;

namespace weld {

/// 界面语言的读取 / 保存 / 安装。
class AppLanguage {
public:
    /// 候选语言代码，与 PropertyPanel 的语言下拉一致。
    ///
    /// ⚠️ 顺序即界面顺序。zh-CN 放第一位当默认值 —— 这是源语言，
    ///    选了它就不装任何翻译器。
    static QStringList candidates();

    /// 语言代码 → 显示名（「繁體中文」/「简体中文」/「English」）。
    static QString displayName(const QString& code);

    /// 显示名 → 语言代码；认不出返回空。
    static QString codeForDisplayName(const QString& name);

    /// 从 QSettings 读当前语言；没设过返回 zh-CN。
    static QString current();

    /// 保存语言（下次启动生效）。
    static void setCurrent(const QString& code);

    /// 安装对应翻译器。启动时、建任何界面**之前**调。
    ///
    /// @return 是否装上了翻译器（zh-CN 与「找不到 .qm」都返回 false，
    ///         但两者含义不同 —— 前者是预期行为，后者应写日志）。
    static bool install(QCoreApplication& app);

    /// 翻译文件所在目录（按优先级）。供测试与排查用。
    static QStringList searchPaths();
};

}  // namespace weld