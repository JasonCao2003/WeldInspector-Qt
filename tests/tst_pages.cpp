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
#include <QComboBox>
#include <QHeaderView>
#include <QItemSelectionModel>
#include <QLabel>
#include <QLineEdit>
#include <QMenuBar>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QStackedWidget>
#include <QThread>
#include <QKeySequenceEdit>
#include <QListWidget>
#include <QTableWidget>

#include "app/paths.h"
#include "db/database.h"
#include "db/repository.h"
#include "ui/main_window.h"
#include "ui/pages/history_page.h"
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
    void settingsSubmoduleButtonsSwitch();
    void settingsTableColumnsAreAdaptive();
    void defectTablesFillTheirViewport();
    void historyMultiSelectAndBatchDelete();
    void historyPaginationSplitsPages();
    void settingsMovedToMenuBar();
    void logsMovedToTopBar();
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

    // ⚠️ 设置页现在是「顶部按钮 + 子模块堆叠」，「快捷键」不再铺在页面底部。
    //    先点顶部那个可勾选、标题为「界面」的按钮（快捷键在「界面」子模块里）
    //    切过去，再截图。
    SettingsPage* page = fixture.window->findChild<SettingsPage*>();
    if (page != nullptr) {
        const QList<QPushButton*> buttons = page->findChildren<QPushButton*>();
        for (QPushButton* button : buttons) {
            if (button->isCheckable() && button->text() == QStringLiteral("界面")) {
                button->click();
                break;
            }
        }
        QCoreApplication::processEvents();
    }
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
    // 复核台的 14 个动作 + 菜单项都该在里面。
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

void PagesTest::settingsSubmoduleButtonsSwitch() {
    WindowFixture fixture;
    QVERIFY(QTest::qWaitForWindowExposed(fixture.window.get(), 2000));
    SettingsPage* page = fixture.window->findChild<SettingsPage*>();
    QVERIFY(page != nullptr);
    fixture.window->gotoPage(kPageSettings);
    QCoreApplication::processEvents();

    auto* stack = page->findChild<QStackedWidget*>();
    QVERIFY2(stack != nullptr, "设置页没有子模块堆叠");
    // 已按需求整合为四个子模块：（界面、快捷键）（运行参数、模型管理）
    // （缺陷类别、评定判据）（数据）。
    QVERIFY2(stack->count() == 4,
             qPrintable(QStringLiteral("设置页子模块应为 4 个，实际 %1 个").arg(stack->count())));

    // 顶部的可勾选按钮就是子模块切换按钮，数量应与堆叠页一一对应。
    QList<QPushButton*> nav;
    for (QPushButton* button : page->findChildren<QPushButton*>()) {
        if (button->isCheckable()) nav << button;
    }
    QCOMPARE(nav.size(), stack->count());

    // 逐个点：堆叠跟着切，且同一时刻只有一个按钮处于按下态。
    for (int i = 0; i < nav.size(); ++i) {
        nav.at(i)->click();
        QCOMPARE(stack->currentIndex(), i);
        QVERIFY2(nav.at(i)->isChecked(), "点过的子模块按钮没有保持按下");
        int checked = 0;
        for (QPushButton* button : nav) checked += button->isChecked() ? 1 : 0;
        QCOMPARE(checked, 1);
    }
}

void PagesTest::settingsTableColumnsAreAdaptive() {
    WindowFixture fixture;
    QVERIFY(QTest::qWaitForWindowExposed(fixture.window.get(), 2000));
    SettingsPage* page = fixture.window->findChild<SettingsPage*>();
    QVERIFY(page != nullptr);
    fixture.window->gotoPage(kPageSettings);
    QCoreApplication::processEvents();

    auto* stack = page->findChild<QStackedWidget*>();
    QVERIFY(stack != nullptr);

    // 顶部可勾选按钮 = 子模块切换按钮，逐个切过去，逐个检查那张表。
    QList<QPushButton*> nav;
    for (QPushButton* button : page->findChildren<QPushButton*>()) {
        if (button->isCheckable()) nav << button;
    }
    QCOMPARE(nav.size(), stack->count());

    int checkedTables = 0;
    for (int i = 0; i < stack->count(); ++i) {
        nav.at(i)->click();
        QTest::qWait(30);  // 等页面布局与 viewport 尺寸落定
        QWidget* submodule = stack->widget(i);
        for (QTableWidget* table : submodule->findChildren<QTableWidget*>()) {
            QVERIFY(table->columnCount() > 0);
            // 每一列都可拖动。
            for (int column = 0; column < table->columnCount(); ++column) {
                QCOMPARE(table->horizontalHeader()->sectionResizeMode(column),
                         QHeaderView::Interactive);
            }
            // 自适应：列宽合计应铺满视口（内容没占满时按比例填满）。
            const int viewport = table->viewport()->width();
            QVERIFY2(viewport > 0, "表格视口宽度为 0");
            int sum = 0;
            for (int column = 0; column < table->columnCount(); ++column)
                sum += table->columnWidth(column);
            // 留 16px 余量（fitColumnsToContent 的 margin），再加一点容差。
            QVERIFY2(std::abs(sum - viewport) <= 40,
                     qPrintable(QStringLiteral("第 %1 张表列宽合计 %2 未铺满视口 %3")
                                    .arg(checkedTables)
                                    .arg(sum)
                                    .arg(viewport)));
            ++checkedTables;
        }
    }
    QVERIFY2(checkedTables >= 4, "设置页里应至少有四张表格（模型 / 类别 / 判据 / 快捷键）");
}

void PagesTest::defectTablesFillTheirViewport() {
    WindowFixture fixture;
    QVERIFY(QTest::qWaitForWindowExposed(fixture.window.get(), 2000));

    // 当前可见页面上的缺陷表：表头第一列是「类别」、共 5 列。
    const auto visibleDefectTable = [&]() -> QTableWidget* {
        for (QTableWidget* table : fixture.window->findChildren<QTableWidget*>()) {
            if (!table->isVisible() || table->columnCount() != 5) continue;
            const QTableWidgetItem* first = table->horizontalHeaderItem(0);
            if (first != nullptr && first->text() == QStringLiteral("类别")) return table;
        }
        return nullptr;
    };

    const auto checkFills = [&](const QString& pageName, QStringList* outHeaders) {
        QTableWidget* table = visibleDefectTable();
        QVERIFY2(table != nullptr, qPrintable(QStringLiteral("%1：找不到缺陷表").arg(pageName)));
        // 交给 QHeaderView：各列按内容定宽、最后一列铺满。
        for (int c = 0; c < table->columnCount(); ++c) {
            QCOMPARE(table->horizontalHeader()->sectionResizeMode(c),
                     QHeaderView::ResizeToContents);
        }
        QVERIFY(table->horizontalHeader()->stretchLastSection());
        // ⚠️ 空表（0 缺陷）也必须把表头铺满视口 —— 早先只在有行时算列宽，
        //    空列表就停在默认宽度、右侧留一条空白。
        const int viewport = table->viewport()->width();
        QVERIFY2(viewport > 0, "缺陷表视口宽度为 0");
        int sum = 0;
        for (int c = 0; c < table->columnCount(); ++c) sum += table->columnWidth(c);
        QVERIFY2(std::abs(sum - viewport) <= 8,
                 qPrintable(QStringLiteral("%1：缺陷表列宽合计 %2 未铺满视口 %3")
                                .arg(pageName)
                                .arg(sum)
                                .arg(viewport)));
        outHeaders->clear();
        for (int c = 0; c < table->columnCount(); ++c)
            outHeaders->append(table->horizontalHeaderItem(c)->text());
    };

    QStringList detectionHeaders;
    QStringList reviewHeaders;

    fixture.window->gotoPage(kPageDetection);
    QTest::qWait(50);
    checkFills(QStringLiteral("智能评片"), &detectionHeaders);
    QVERIFY(fixture.window->grab().save(QStringLiteral("detection_page.png")));

    fixture.window->gotoPage(kPageReview);
    QTest::qWait(50);
    checkFills(QStringLiteral("人工复核"), &reviewHeaders);

    // 两张表的表头必须**完全一致**（列名与顺序）—— 之前一张是「面积(px²)」，
    // 另一张是「超标」，同一批缺陷在两个页面看到的列对不上。
    QCOMPARE(reviewHeaders, detectionHeaders);
}

void PagesTest::historyMultiSelectAndBatchDelete() {
    WindowFixture fixture;
    QVERIFY(QTest::qWaitForWindowExposed(fixture.window.get(), 2000));

    // 造两条记录。
    NewImage a;
    a.fileName = QStringLiteral("a.png");
    a.filePath = QStringLiteral("images/a.png");
    a.fileFormat = QStringLiteral("IMAGE");
    a.width = 10;
    a.height = 10;
    const qint64 idA = fixture.repo->createImage(a);
    // ⚠️ image_no 是「IMG+时间戳(含百分秒)」的 UNIQUE 键；连续两次 createImage
    //    落在同一百分秒会撞键。隔一下再造第二条。
    QThread::msleep(20);
    NewImage b = a;
    b.fileName = QStringLiteral("b.png");
    b.filePath = QStringLiteral("images/b.png");
    const qint64 idB = fixture.repo->createImage(b);
    QVERIFY(idA > 0 && idB > 0);

    fixture.window->gotoPage(kPageHistory);
    QCoreApplication::processEvents();

    HistoryPage* page = fixture.window->findChild<HistoryPage*>();
    QVERIFY(page != nullptr);
    QTableWidget* table = page->findChild<QTableWidget*>();
    QVERIFY(table != nullptr);

    // 多选（ExtendedSelection），且 image_id 存在第 0 列 UserRole ——
    // 表格开着排序，行序不可靠。
    QCOMPARE(table->selectionMode(), QAbstractItemView::ExtendedSelection);
    QCOMPARE(table->rowCount(), 2);
    QVERIFY(table->item(0, 0)->data(Qt::UserRole).toLongLong() > 0);

    table->selectionModel()->select(table->model()->index(0, 0),
                                    QItemSelectionModel::Select | QItemSelectionModel::Rows);
    table->selectionModel()->select(table->model()->index(1, 0),
                                    QItemSelectionModel::Select | QItemSelectionModel::Rows);

    const QVector<qint64> ids = page->selectedImageIds();
    QCOMPARE(ids.size(), 2);
    QVERIFY(ids.contains(idA));
    QVERIFY(ids.contains(idB));
}

void PagesTest::historyPaginationSplitsPages() {
    WindowFixture fixture;
    QVERIFY(QTest::qWaitForWindowExposed(fixture.window.get(), 2000));

    // 建 12 条记录（image_no 是「IMG+百分秒」的 UNIQUE 键，隔开避免撞键）。
    for (int i = 0; i < 12; ++i) {
        NewImage image;
        image.fileName = QStringLiteral("p%1.png").arg(i);
        image.filePath = QStringLiteral("images/p%1.png").arg(i);
        image.fileFormat = QStringLiteral("IMAGE");
        image.width = 10;
        image.height = 10;
        QVERIFY(fixture.repo->createImage(image) > 0);
        QThread::msleep(20);
    }

    fixture.window->gotoPage(kPageHistory);
    QCoreApplication::processEvents();

    HistoryPage* page = fixture.window->findChild<HistoryPage*>();
    QVERIFY(page != nullptr);
    QTableWidget* table = page->findChild<QTableWidget*>();
    QVERIFY(table != nullptr);

    // 切到「每页 10」→ 12 条分两页。
    QComboBox* pageSize = page->findChild<QComboBox*>(QStringLiteral("historyPageSize"));
    QVERIFY(pageSize != nullptr);
    const int index = pageSize->findData(10);
    QVERIFY(index >= 0);
    pageSize->setCurrentIndex(index);
    QCoreApplication::processEvents();

    QLabel* pageLabel = page->findChild<QLabel*>(QStringLiteral("historyPageLabel"));
    QVERIFY(pageLabel != nullptr);
    QCOMPARE(table->rowCount(), 10);
    QVERIFY(pageLabel->text().contains(QStringLiteral("1 / 2")));

    QPushButton* next = page->findChild<QPushButton*>(QStringLiteral("historyNext"));
    QVERIFY(next != nullptr);
    next->click();
    QCoreApplication::processEvents();
    QCOMPARE(table->rowCount(), 2);
    QVERIFY(pageLabel->text().contains(QStringLiteral("2 / 2")));
    QVERIFY(!next->isEnabled());

    QPushButton* first = page->findChild<QPushButton*>(QStringLiteral("historyFirst"));
    QVERIFY(first != nullptr);
    first->click();
    QCoreApplication::processEvents();
    QCOMPARE(table->rowCount(), 10);
    QVERIFY(pageLabel->text().contains(QStringLiteral("1 / 2")));
}

void PagesTest::settingsMovedToMenuBar() {
    WindowFixture fixture;
    QVERIFY(QTest::qWaitForWindowExposed(fixture.window.get(), 2000));

    // 左侧导航既没有「设置」也没有「日志」（行数 = 页数 - 2）。
    QListWidget* nav = fixture.window->findChild<QListWidget*>();
    QVERIFY(nav != nullptr);
    QCOMPARE(nav->count(), int(kPageCount) - 2);
    for (int i = 0; i < nav->count(); ++i) {
        QVERIFY2(!nav->item(i)->text().contains(QStringLiteral("设置")),
                 "「设置」应已从左侧导航移除");
        QVERIFY2(!nav->item(i)->text().contains(QStringLiteral("日志")),
                 "「日志」应已从左侧导航移除");
    }

    // 顶部菜单栏有「设置」动作，触发即打开设置页。
    QAction* settingsAction =
        fixture.window->findChild<QAction*>(QStringLiteral("OpenSettings"));
    QVERIFY2(settingsAction != nullptr, "菜单栏里找不到「设置」动作");
    settingsAction->trigger();
    QCoreApplication::processEvents();
    QCOMPARE(fixture.window->currentPageIndex(), int(kPageSettings));
}

void PagesTest::logsMovedToTopBar() {
    WindowFixture fixture;
    QVERIFY(QTest::qWaitForWindowExposed(fixture.window.get(), 2000));

    // 顶部只剩「设置 / 日志 / 关于」三个**同级**按钮，没有「文件」「帮助」
    // 两个下拉菜单。
    const QList<QAction*> top = fixture.window->menuBar()->actions();
    QCOMPARE(top.size(), 3);
    for (QAction* action : top) {
        QVERIFY2(action->menu() == nullptr, "顶部不该再有下拉菜单");
        QVERIFY2(!action->text().contains(QStringLiteral("文件")),
                 "顶部不该再有「文件」按钮");
        QVERIFY2(!action->text().contains(QStringLiteral("帮助")),
                 "顶部不该再有「帮助」按钮");
    }

    // 「日志」入口在顶部按钮里（动作对象名 OpenLogsPage），触发即打开日志页。
    QAction* logsAction =
        fixture.window->findChild<QAction*>(QStringLiteral("OpenLogsPage"));
    QVERIFY2(logsAction != nullptr, "顶部找不到「日志」动作");
    logsAction->trigger();
    QCoreApplication::processEvents();
    QCOMPARE(fixture.window->currentPageIndex(), int(kPageLogs));

    // 「关于」也在顶部；「打开日志目录」不再作为独立动作存在
    //（日志页底部本就有同名按钮）。
    QVERIFY(fixture.window->findChild<QAction*>(QStringLiteral("About")) != nullptr);
    QVERIFY(fixture.window->findChild<QAction*>(QStringLiteral("OpenLogs")) == nullptr);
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