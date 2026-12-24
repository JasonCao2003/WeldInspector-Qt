#pragma once

#include <QObject>
#include <QString>
#include <QStringList>

class QApplication;

namespace weld {

inline constexpr const char* kBundledFontRelative = "assets/fonts";

// 优先选的中文字体名，按顺序试
const QStringList& preferredCjkFamilies();

// 定位随包字体目录
QString bundledFontDir();

// 解析并注册中文字体，幂等（结果缓存在静态里，第二次调用直接返回）
QString ensureCjkFont(QApplication* app = nullptr);

// 已解析出的字体名（还没解析过 = 空串）
QString resolvedCjkFont();

// 清掉解析缓存，只给测试用：换字体目录 / 装完系统字体后重新解析
void resetCjkFontCache();


class CjkFontManager : public QObject {
    Q_OBJECT

public:
    static CjkFontManager* instance();

    // 等价于 weld::ensureCjkFont()，保留单例形态方便内部复用
    QString ensure(QApplication* app = nullptr);

    // 当前已解析的字体名；空串表示还没解析出来
    QString resolved() const { return m_resolved; }

    // 清缓存（测试用）
    void reset() { m_resolved.clear(); }

signals:
    // 本次调用真正解析出一款字体时发出（缓存命中不再发，避免启动时刷屏）
    void fontResolved(const QString& family);

private:
    explicit CjkFontManager() = default;

    // 依次试系统字体 → 注册随包字体
    QString resolve();

    QString m_resolved;
};

}
