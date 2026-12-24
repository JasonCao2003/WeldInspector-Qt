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

}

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
    WindowFixture fixture;
    QVERIFY(QTest::qWaitForWindowExposed(fixture.window.get(), 2000));
    fixture.window->gotoPage(kPageSettings);
    QTest::qWait(200);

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
    QVERIFY2(table->rowCount() >= 13,
             qPrintable(QStringLiteral("快捷键表只有 %1 行").arg(table->rowCount())));

    int editors = 0;
    int locked = 0;
    for (int row = 0; row < table->rowCount(); ++row) {
        QVERIFY2(table->item(row, 0) != nullptr, "功能列缺失");
        QVERIFY2(!table->item(row, 0)->text().isEmpty(), "功能名为空");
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
    QCOMPARE(editors + locked, table->rowCount());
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
    QVERIFY2(stack->count() == 4,
             qPrintable(QStringLiteral("设置页子模块应为 4 个，实际 %1 个").arg(stack->count())));

    QList<QPushButton*> nav;
    for (QPushButton* button : page->findChildren<QPushButton*>()) {
        if (button->isCheckable()) nav << button;
    }
    QCOMPARE(nav.size(), stack->count());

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

    QList<QPushButton*> nav;
    for (QPushButton* button : page->findChildren<QPushButton*>()) {
        if (button->isCheckable()) nav << button;
    }
    QCOMPARE(nav.size(), stack->count());

    int checkedTables = 0;
    for (int i = 0; i < stack->count(); ++i) {
        nav.at(i)->click();
        QTest::qWait(30);
        QWidget* submodule = stack->widget(i);
        for (QTableWidget* table : submodule->findChildren<QTableWidget*>()) {
            QVERIFY(table->columnCount() > 0);
            for (int column = 0; column < table->columnCount(); ++column) {
                QCOMPARE(table->horizontalHeader()->sectionResizeMode(column),
                         QHeaderView::Interactive);
            }
            const int viewport = table->viewport()->width();
            QVERIFY2(viewport > 0, "表格视口宽度为 0");
            int sum = 0;
            for (int column = 0; column < table->columnCount(); ++column)
                sum += table->columnWidth(column);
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
        for (int c = 0; c < table->columnCount(); ++c) {
            QCOMPARE(table->horizontalHeader()->sectionResizeMode(c),
                     QHeaderView::ResizeToContents);
        }
        QVERIFY(table->horizontalHeader()->stretchLastSection());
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

    QCOMPARE(reviewHeaders, detectionHeaders);
}

void PagesTest::historyMultiSelectAndBatchDelete() {
    WindowFixture fixture;
    QVERIFY(QTest::qWaitForWindowExposed(fixture.window.get(), 2000));

    NewImage a;
    a.fileName = QStringLiteral("a.png");
    a.filePath = QStringLiteral("images/a.png");
    a.fileFormat = QStringLiteral("IMAGE");
    a.width = 10;
    a.height = 10;
    const qint64 idA = fixture.repo->createImage(a);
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

    QListWidget* nav = fixture.window->findChild<QListWidget*>();
    QVERIFY(nav != nullptr);
    QCOMPARE(nav->count(), int(kPageCount) - 2);
    for (int i = 0; i < nav->count(); ++i) {
        QVERIFY2(!nav->item(i)->text().contains(QStringLiteral("设置")),
                 "「设置」应已从左侧导航移除");
        QVERIFY2(!nav->item(i)->text().contains(QStringLiteral("日志")),
                 "「日志」应已从左侧导航移除");
    }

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

    const QList<QAction*> top = fixture.window->menuBar()->actions();
    QCOMPARE(top.size(), 3);
    for (QAction* action : top) {
        QVERIFY2(action->menu() == nullptr, "顶部不该再有下拉菜单");
        QVERIFY2(!action->text().contains(QStringLiteral("文件")),
                 "顶部不该再有「文件」按钮");
        QVERIFY2(!action->text().contains(QStringLiteral("帮助")),
                 "顶部不该再有「帮助」按钮");
    }

    QAction* logsAction =
        fixture.window->findChild<QAction*>(QStringLiteral("OpenLogsPage"));
    QVERIFY2(logsAction != nullptr, "顶部找不到「日志」动作");
    logsAction->trigger();
    QCoreApplication::processEvents();
    QCOMPARE(fixture.window->currentPageIndex(), int(kPageLogs));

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

    editor->setKeySequence(QKeySequence(QStringLiteral("Ctrl+Alt+Shift+F9")));
    QCoreApplication::processEvents();

    QCOMPARE(fixture.window->shortcuts()->current(id),
             QKeySequence(QStringLiteral("Ctrl+Alt+Shift+F9")));

    editor->setKeySequence(QKeySequence(QStringLiteral("Ctrl+Alt+F8")));
    QCoreApplication::processEvents();
    QCOMPARE(fixture.window->shortcuts()->current(id),
             QKeySequence(QStringLiteral("Ctrl+Alt+F8")));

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

    QMetaObject::invokeMethod(page, "reloadShortcuts", Qt::DirectConnection);
    QCoreApplication::processEvents();
    QMetaObject::invokeMethod(page, "reloadShortcuts", Qt::DirectConnection);
    QCoreApplication::processEvents();

    QVERIFY(table->rowCount() >= 13);
}

void PagesTest::factoryShortcutsHaveNoConflicts() {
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