// 页面级冒烟：**每一页都能打开、来回切、反复切**。
//
// 为什么单开一个文件：`tst_review_page` 只覆盖复核台，其余四页从来没有
// 被任何测试打开过。于是「点一下设置页就闪退」这种问题能一路活到用户手上 ——
// 而它其实是个秒级可复现的栈溢出。
//
// ⚠️ 光「能打开」还不够。这批用例的重点是**重入**与**重复进入**：
//    崩溃往往发生在第二次、第三次切进同一页时（控件已存在，但状态没清），
//    或者某处「程序性地改控件 → 触发自己的槽 → 又改控件」的循环里。
#include <QtTest>

#include <QAction>
#include <QApplication>
#include <QLineEdit>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QKeySequenceEdit>
#include <QTableWidget>

#include "app/paths.h"
#include "db/database.h"
#include "db/repository.h"
#include "ui/main_window.h"
#include "ui/pages/settings_page.h"
#include "ui/shortcut_manager.h"

using namespace weld;

namespace {

// 页序常量直接用 main_window.h 里的 kPage*（它们已经是 namespace weld 的
// 公开常量）—— 自己再定义一份会构成重定义歧义，而且以后加页面时
// 这份"影子表"不会跟着更新。

/// 一个临时目录里的完整窗口。
struct WindowFixture {
    QTemporaryDir dir;
    std::unique_ptr<AppPaths> paths;
    std::unique_ptr<Database> db;
    std::unique_ptr<Repository> repo;
    std::unique_ptr<MainWindow> window;

    WindowFixture() {
        if (!dir.isValid()) return;
        paths = std::make_unique<AppPaths>(AppPaths::create(dir.path()));
        paths->ensure();
        db = std::make_unique<Database>(paths->dbPath);
        db->initSchema();
        repo = std::make_unique<Repository>(*db, paths->dataDir);

        window = std::make_unique<MainWindow>(*paths, *db, *repo);
        window->show();
    }
};

}  // namespace

class PagesTest : public QObject {
    Q_OBJECT

private slots:
    void everyPageOpens();
    void saveSettingsPageScreenshot();
    void switchingBackAndForthIsStable();
    void settingsShortcutTableIsPopulated();
    void editingShortcutFromTheTableIsApplied();
    void resettingShortcutsDoesNotRecurse();
    void factoryShortcutsHaveNoConflicts();

private:
    static QTableWidget* shortcutTable(SettingsPage* page);
};

QTableWidget* PagesTest::shortcutTable(SettingsPage* page) {
    if (page == nullptr) return nullptr;
    // 「快捷键」分组里唯一一个两列表格。
    for (QTableWidget* table : page->findChildren<QTableWidget*>()) {
        if (table->columnCount() == 2) return table;
    }
    return nullptr;
}

void PagesTest::everyPageOpens() {
    WindowFixture fixture;
    QVERIFY(fixture.dir.isValid());
    QVERIFY(fixture.window != nullptr);
    QVERIFY(QTest::qWaitForWindowExposed(fixture.window.get(), 2000));

    for (int page = 0; page < kPageCount; ++page) {
        fixture.window->gotoPage(page);
        QCoreApplication::processEvents();
        QCOMPARE(fixture.window->currentPageIndex(), page);
    }
}

void PagesTest::saveSettingsPageScreenshot() {
    // 设置页截一张，人工核对快捷键表长什么样（录制控件、保留键的只读行）。
    WindowFixture fixture;
    QVERIFY(QTest::qWaitForWindowExposed(fixture.window.get(), 2000));
    fixture.window->gotoPage(kPageSettings);
    QTest::qWait(200);

    // 快捷键分组在页面底部，滚下去才看得到。
    SettingsPage* page = fixture.window->findChild<SettingsPage*>();
    if (page != nullptr) {
        if (auto* area = page->findChild<QScrollArea*>()) {
            area->verticalScrollBar()->setValue(area->verticalScrollBar()->maximum());
        }
    }
    QCoreApplication::processEvents();
    QTest::qWait(100);
    QVERIFY(fixture.window->grab().save(QStringLiteral("settings_page.png")));
}

void PagesTest::switchingBackAndForthIsStable() {
    WindowFixture fixture;
    QVERIFY(QTest::qWaitForWindowExposed(fixture.window.get(), 2000));

    // ⚠️ 来回切三轮。崩溃常出现在「第二次进同一页」—— 控件已经存在，
    //    但有人没清状态（或反方向：重复初始化导致信号被连了两次）。
    const int order[] = {kPageSettings, kPageDetection, kPageReview,
                         kPageSettings, kPageLogs,     kPageHistory,
                         kPageSettings, kPageReview,   kPageDetection};
    for (int page : order) {
        fixture.window->gotoPage(page);
        QCoreApplication::processEvents();
        QCOMPARE(fixture.window->currentPageIndex(), page);
    }
}

void PagesTest::settingsShortcutTableIsPopulated() {
    WindowFixture fixture;
    QVERIFY(QTest::qWaitForWindowExposed(fixture.window.get(), 2000));

    SettingsPage* page = fixture.window->findChild<SettingsPage*>();
    QVERIFY2(page != nullptr, "找不到设置页");
    fixture.window->gotoPage(kPageSettings);
    QCoreApplication::processEvents();

    QTableWidget* table = shortcutTable(page);
    QVERIFY2(table != nullptr, "设置页里没有快捷键表");
    // 复核台的 13 个动作 + 菜单项都该在里面。
    QVERIFY2(table->rowCount() >= 13,
             qPrintable(QStringLiteral("快捷键表只有 %1 行").arg(table->rowCount())));

    // 每行都该有功能名，以及「录制控件」或「只读文本」二者之一。
    //
    // ⚠️ 第二列不再一律是 QTableWidgetItem：可自定义的行装的是
    //    QKeySequenceEdit（setCellWidget），保留键才是只读文本。
    //    只查 item() 会把正常状态误判成「列缺失」。
    int editors = 0;
    int locked = 0;
    for (int row = 0; row < table->rowCount(); ++row) {
        QVERIFY2(table->item(row, 0) != nullptr, "功能列缺失");
        QVERIFY2(!table->item(row, 0)->text().isEmpty(), "功能名为空");
        // 功能名里不该残留助记符。
        QVERIFY2(!table->item(row, 0)->text().contains(QLatin1Char('&')),
                 qPrintable(QStringLiteral("功能名没去掉助记符：%1")
                                .arg(table->item(row, 0)->text())));

        if (qobject_cast<QKeySequenceEdit*>(table->cellWidget(row, 1)) != nullptr) {
            ++editors;
        } else {
            QVERIFY2(table->item(row, 1) != nullptr,
                     qPrintable(QStringLiteral("第 %1 行既没有录制控件也没有文本")
                                    .arg(row)));
            ++locked;
        }
    }
    // 每一行都被归到两类之一。
    QCOMPARE(editors + locked, table->rowCount());
    // ⚠️ 不写死「可录制行 == 13」：其中「拖动画布」的默认键是**空格**，
    //    属于保留键，会被归到只读那一类（12 个可录 + 1 个保留）。
    //    写死数字的话，以后增减一个带保留键的动作就会红，而那是正常改动。
    QVERIFY2(editors >= 12, qPrintable(QStringLiteral("可录制行只有 %1 个").arg(editors)));
    QVERIFY2(editors > locked, "保留键不该比可改键还多");
}

void PagesTest::editingShortcutFromTheTableIsApplied() {
    WindowFixture fixture;
    QVERIFY(QTest::qWaitForWindowExposed(fixture.window.get(), 2000));
    fixture.window->gotoPage(kPageSettings);
    QCoreApplication::processEvents();

    SettingsPage* page = fixture.window->findChild<SettingsPage*>();
    QVERIFY(page != nullptr);
    QTableWidget* table = shortcutTable(page);
    QVERIFY(table != nullptr);
    QVERIFY(fixture.window->shortcuts() != nullptr);

    // 找一行有录制控件的（保留键是只读文本，没有控件）。
    int row = -1;
    for (int candidate = 0; candidate < table->rowCount(); ++candidate) {
        if (qobject_cast<QKeySequenceEdit*>(table->cellWidget(candidate, 1)) != nullptr) {
            row = candidate;
            break;
        }
    }
    QVERIFY2(row >= 0, "没有任何一行带录制控件 —— 用户改不了快捷键");

    auto* editor = qobject_cast<QKeySequenceEdit*>(table->cellWidget(row, 1));
    QVERIFY(editor != nullptr);
    const QString id = table->item(row, 0)->data(Qt::UserRole).toString();
    QVERIFY(!id.isEmpty());

    // 模拟用户按键录制。
    //
    // ⚠️ 这一步以前会**无限递归**：控件改样式 → cellChanged →
    //    onShortcutEdited → refreshShortcutConflicts → 又改样式（栈溢出）。
    //    现在录制控件与渲染彻底分开，那条环不存在了。
    editor->setKeySequence(QKeySequence(QStringLiteral("Ctrl+Alt+Shift+F9")));
    QCoreApplication::processEvents();

    QCOMPARE(fixture.window->shortcuts()->current(id),
             QKeySequence(QStringLiteral("Ctrl+Alt+Shift+F9")));

    // 再改一次：连续录制也不该出问题。
    editor->setKeySequence(QKeySequence(QStringLiteral("Ctrl+Alt+F8")));
    QCoreApplication::processEvents();
    QCOMPARE(fixture.window->shortcuts()->current(id),
             QKeySequence(QStringLiteral("Ctrl+Alt+F8")));

    // 清除绑定也要生效（空序列是有意义的设置）。
    editor->clear();
    QCoreApplication::processEvents();
    QVERIFY2(fixture.window->shortcuts()->current(id).isEmpty(), "清除绑定没生效");
}

void PagesTest::resettingShortcutsDoesNotRecurse() {
    WindowFixture fixture;
    QVERIFY(QTest::qWaitForWindowExposed(fixture.window.get(), 2000));
    fixture.window->gotoPage(kPageSettings);
    QCoreApplication::processEvents();

    SettingsPage* page = fixture.window->findChild<SettingsPage*>();
    QVERIFY(page != nullptr);
    QTableWidget* table = shortcutTable(page);
    QVERIFY(table != nullptr);

    // ⚠️ 直接调 reloadShortcuts() 而不是 onResetShortcuts()：后者会先弹
    //    确认框，离屏下模态框会一直等下去（实测挂满 300s 超时）。
    //    reloadShortcuts 正是那条递归路径的一环，验它就够了。
    QMetaObject::invokeMethod(page, "reloadShortcuts", Qt::DirectConnection);
    QCoreApplication::processEvents();
    // 再来一遍：第二次进入时控件已存在、状态没清，才是最容易出事的时刻。
    QMetaObject::invokeMethod(page, "reloadShortcuts", Qt::DirectConnection);
    QCoreApplication::processEvents();

    // 能走到这里就说明没有递归爆栈。表还得在、还得有内容。
    QVERIFY(table->rowCount() >= 13);
}

void PagesTest::factoryShortcutsHaveNoConflicts() {
    // ⚠️ **出厂默认值之间不能有冲突**。同键多动作时 Qt 不报错，只是其中
    //    一个永远不触发 —— 用户会以为那个按钮坏了，而界面上看不出原因。
    //
    //    这条抓到过一个真 bug：「顺时针旋转 90°」和「直尺」都绑了 `R`。
    //    是截图里那句「有 2 组快捷键冲突」暴露出来的 —— 也就是说，
    //    功能一直是坏的，但没人发现，因为设置页此前一点就崩，根本打不开。
    WindowFixture fixture;
    QVERIFY(QTest::qWaitForWindowExposed(fixture.window.get(), 2000));

    ShortcutManager* manager = fixture.window->shortcuts();
    QVERIFY(manager != nullptr);

    const QHash<QString, QStringList> conflicts = manager->conflicts();
    if (!conflicts.isEmpty()) {
        QStringList lines;
        for (auto it = conflicts.constBegin(); it != conflicts.constEnd(); ++it) {
            lines << QStringLiteral("%1 (%2) ←→ %3")
                         .arg(manager->displayName(it.key()),
                              manager->current(it.key()).toString(),
                              it.value().join(QStringLiteral(", ")));
        }
        QFAIL(qPrintable(QStringLiteral("出厂快捷键有 %1 处冲突：\n%2")
                             .arg(conflicts.size())
                             .arg(lines.join(QStringLiteral("\n")))));
    }
    QVERIFY2(conflicts.isEmpty(), "出厂默认快捷键互相冲突");
}

QTEST_MAIN(PagesTest)
#include "tst_pages.moc"