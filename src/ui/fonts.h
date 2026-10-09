// 中文字体注册：保证界面上不会出现豆腐块。
//
// 对应 Python 版 weldinspector/ui/fonts.py。
//
// 为什么需要它
// ------------
// 这个应用的界面**全是中文**。而 Linux 最小化安装（以及不少国产发行版的
// 精简安装）默认一个 CJK 字体都没有，Qt 会用 fallback 画方框，用户看到的是
// 满屏「□」。Windows / macOS 自带中文字体，不受影响。
//
// 做法
// ----
// 打包时随包带一份思源黑体（Source Han Sans SC，OFL 协议，可自由再分发），
// 启动时用 QFontDatabase 注册。注册过的字体会进入**应用私有字体**，
// 优先级高于系统字体，但不会污染系统 —— 卸载时不需要清理什么。
//
// ⚠️ **必须**在创建任何控件之前调用 ensureCjkFont()，否则已经建好的
//    控件会沿用旧字体。
//
// ⚠️ 找不到 CJK 字体时**不抛异常**：界面难看总比起不来强，日志里记一条
//    ERROR 就行。这条是硬要求，不能改。
#pragma once

#include <QObject>
#include <QString>
#include <QStringList>

class QApplication;

namespace weld {

/// 随包字体目录（相对程序根），与打包脚本 spec/datas 的目标目录同基准。
/// 实际解析走 AppPaths::resourcePath()，这里只保留这份「相对路径」常量。
inline constexpr const char* kBundledFontRelative = "assets/fonts";

/// 优先选的中文字体名，按顺序试。第一个系统里已有的就直接用，
/// 省掉解析十几 MB 字体文件的开销。
const QStringList& preferredCjkFamilies();

/// 定位随包字体目录。目录不存在时也返回那个路径，好让日志能报出来。
QString bundledFontDir();

/// 解析并注册中文字体，**幂等**（结果缓存在静态里，第二次调用直接返回）。
///
/// @param app 传入 QApplication 时会把它设为应用默认字体；
///            传 nullptr 表示「只注册，不改默认」。
/// @return 实际选中的字体名；一个可用的都没找到时返回**空串**
///         （此时界面可能显示方框，但不该因此崩溃）。
QString ensureCjkFont(QApplication* app = nullptr);

/// 已解析出的字体名（还没解析过 = 空串）。
QString resolvedCjkFont();

/// 清掉解析缓存，**只给测试用**：换字体目录 / 装完系统字体后重新解析。
void resetCjkFontCache();

// -- Q_OBJECT 包装 ----------------------------------------------------------
//
// 单独一个 free function 就够了，但我们要它是个 QObject：
//   * 「字体解析完成」值得发一条信号，让启动页 / 设置页把最终生效的字体记进
//     日志或显示出来，而不用自己去猜 ensureCjkFont() 返回过什么；
//   * 顺带把缓存状态收进一个对象里，将来要「运行时换字体」（设置页的
//     预览）不用再引入第二个全局变量。

/// 中文字体解析器（单例）。对外仍然用上面的 free function 即可。
class CjkFontManager : public QObject {
    Q_OBJECT

public:
    static CjkFontManager* instance();

    /// 等价于 weld::ensureCjkFont()，保留单例形态方便内部复用。
    QString ensure(QApplication* app = nullptr);

    /// 当前已解析的字体名；空串表示还没解析出来。
    QString resolved() const { return m_resolved; }

    /// 清缓存（测试用）。
    void reset() { m_resolved.clear(); }

signals:
    /// 本次调用**真正解析出**一款字体时发出（缓存命中不再发，避免启动时刷屏）。
    /// 参数为空串表示「试过了，确实一款都没有」。
    void fontResolved(const QString& family);

private:
    explicit CjkFontManager() = default;

    /// 依次试系统字体 → 注册随包字体。
    QString resolve();

    QString m_resolved;
};

}  // namespace weld
