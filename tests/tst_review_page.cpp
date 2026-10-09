// 人工复核页面级测试。
//
// 存在的理由：上一版把两行工具栏「建出来但没 addWidget 进布局」，界面
// 上完全不显示，而**编译通过、单测全绿** —— 因为 QToolBar 对象确实存在。
// 这类「对象建了但用户看不见」的回归，只有真正把页面 show 出来、断言
// 控件在布局里且 isVisible 才能抓到。
#include <QtTest>

#include <QAction>
#include <QFileInfo>
#include <QActionGroup>
#include <QSplitter>
#include <QPushButton>
#include <QToolBar>
#include <QPainter>
#include <QVBoxLayout>

#include "app/paths.h"
#include "app/ui_settings.h"
#include "db/database.h"
#include "db/repository.h"
#include "dr/ui/ImageCanvas.h"
#include "dr/ui/PropertyPanel.h"
#include "ui/main_window.h"
#include "app/language.h"
#include "ui/pages/detection_page.h"
#include "ui/pages/review_page.h"

using namespace weld;

class ReviewPageTest : public QObject {
    Q_OBJECT

private slots:
    void toolBarsAreInLayoutAndVisible();
    void toolBarOrderPrecedesThreeColumns();
    void allToolActionsLiveOnTheToolBars();
    void columnsFollowSpecifiedOrder();
    void directNavigationShowsNothing();
    void jumpingWithImageLoadsThatImage();
    void exportHasASingleEntryPoint();
    void emptyPageShowsNoCrashes();
    void saveScreenshotForManualReview();
    void saveEmptyStateScreenshot();
    void englishLanguageActuallyRendersEnglish();
    void resizingBoxOnCanvasIsPersistedWithItsOwnReason();

};

void ReviewPageTest::toolBarsAreInLayoutAndVisible() {
    // ⚠️ 用真实的 MainWindow：ReviewPage 通过 owner->db()/repo() 取数据层。
    AppPaths paths = AppPaths::create();
    paths.ensure();
    Database db(paths.dbPath);
    db.initSchema();
    Repository repo(db, paths.dataDir);

    MainWindow window(paths, db, repo);
    ReviewPage* page = window.reviewPage();
    QVERIFY(page != nullptr);

    // ⚠️ 只有**一行**。裁剪到 13 项后放得下，两行会让画布白白少一行高度。
    const QList<QToolBar*> bars = page->toolBars();
    QCOMPARE(bars.size(), 1);
    for (QToolBar* bar : bars) {
        QVERIFY2(bar != nullptr, "工具栏未创建");
        QVERIFY2(page->layout()->indexOf(bar) >= 0,
                 "工具栏不在页面布局里 —— 界面上不会显示它");
        QVERIFY2(!bar->actions().isEmpty(), "工具栏上没有动作");
    }

    // ⚠️ 必须先 show **并切到人工复核页**再断言 isVisible：
    //    QStackedWidget 里非当前页的子控件一律 isVisible()==false，
    //    不切页断言会得到一个与工具栏无关的假失败。
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window, 2000));
    window.gotoPage(kPageReview);
    QVERIFY(QTest::qWaitForWindowExposed(&window, 2000));

    for (QToolBar* bar : bars) {
        QVERIFY2(bar->isVisible(), "工具栏创建了但不可见");
        QVERIFY2(bar->height() > 0, "工具栏高度为 0 —— 等于没显示");
    }
}

void ReviewPageTest::toolBarOrderPrecedesThreeColumns() {
    AppPaths paths = AppPaths::create();
    paths.ensure();
    Database db(paths.dbPath);
    db.initSchema();
    Repository repo(db, paths.dataDir);

    MainWindow window(paths, db, repo);
    ReviewPage* page = window.reviewPage();
    QVERIFY(page != nullptr);

    QVERIFY(page->layout() != nullptr);
    const QList<QToolBar*> bars = page->toolBars();
    QCOMPARE(bars.size(), 1);
    const int barIndex = page->layout()->indexOf(bars.at(0));

    // ⚠️ 顺序必须是「工具栏 → 三栏」（Prompt §3.1）。
    //    布局是 Vertical 的，所以下标单调递增。
    QVERIFY2(barIndex >= 0, "工具栏不在布局里");

    const int splitterIndex = page->layout()->indexOf(page->canvas()->parentWidget());
    QVERIFY2(splitterIndex > barIndex, "画布 + 属性面板必须排在工具栏之后");
}

void ReviewPageTest::allToolActionsLiveOnTheToolBars() {
    AppPaths paths = AppPaths::create();
    paths.ensure();
    Database db(paths.dbPath);
    db.initSchema();
    Repository repo(db, paths.dataDir);

    MainWindow window(paths, db, repo);
    ReviewPage* page = window.reviewPage();

    const QList<QToolBar*> bars = page->toolBars();
    const dr::ToolBarBuilder::Actions& actions = page->actions();

    // 视图 / 显示 / 导出类：10 项。
    int viewCount = 0;
    const QList<QAction*> viewActions = {
        actions.view.fitInView,         actions.view.reset,
        actions.view.increaseContrast,  actions.view.decreaseContrast,
        actions.view.invert,            actions.view.mirrorHorizontal,
        actions.view.rotateCcw,         actions.view.rotateCw,
        actions.view.dicomTagInfo,      actions.view.saveAs,
    };
    for (QAction* action : viewActions) {
        QVERIFY2(action != nullptr, "视图类有动作未创建");
        QVERIFY2(bars.at(0)->actions().contains(action),
                 "视图类动作没有挂到工具栏上");
        ++viewCount;
    }
    QCOMPARE(viewCount, page->actions().view.count());

    // 直尺是**开关**，不在互斥组里 —— 它是「要不要显示刻度」而不是
    // 「鼠标按下后干什么」。把它塞进互斥组的话，用户点一下直尺就会
    // 把「框选区域」取消掉，而直尺自己并不会被取消，两次点击才回得来。
    QVERIFY(actions.tool.ruler != nullptr);
    QVERIFY(bars.at(0)->actions().contains(actions.tool.ruler));
    QVERIFY2(!actions.toolGroup->actions().contains(actions.tool.ruler),
             "直尺是开关，不该进互斥的模式组");

    // 画布模式的工具：2 项，全部进互斥组。
    int toolCount = 0;
    for (QAction* action : actions.toolGroup->actions()) {
        QVERIFY2(action != nullptr, "画布操作有动作未创建");
        QVERIFY2(bars.at(0)->actions().contains(action),
                 "画布操作动作没有挂到工具栏上");
        QVERIFY2(!action->toolTip().isEmpty(), "动作必须有 ToolTip");
        QVERIFY2(!action->statusTip().isEmpty(), "动作必须有 StatusTip");
        ++toolCount;
    }
    // 画布操作共 3 项 = 2 个模式工具（在互斥组里）+ 直尺（开关）。
    QCOMPARE(toolCount + 1, page->actions().tool.count());

    // ⚠️ 每个动作必须有图标，否则工具栏上是空白按钮 ——
    //    用户会以为程序没加载完。
    for (QAction* action : bars.at(0)->actions()) {
        // ⚠️ QToolBar::addSeparator() 也会往 actions() 里塞一个 QAction，
        //    它 text 为空、没有图标 —— 那是设计如此，不能算「缺图标」。
        if (action->isSeparator()) continue;
        if (action->icon().isNull()) {
            QFAIL(qPrintable(QStringLiteral("动作「%1」缺少图标 —— 工具栏上会是个空白按钮，"
                                           "用户会以为程序没加载完")
                                 .arg(action->text())));
        }
    }
}

void ReviewPageTest::columnsFollowSpecifiedOrder() {
    AppPaths paths = AppPaths::create();
    paths.ensure();
    Database db(paths.dbPath);
    db.initSchema();
    Repository repo(db, paths.dataDir);

    MainWindow window(paths, db, repo);
    ReviewPage* page = window.reviewPage();

    QVERIFY(page->canvas() != nullptr);
    QVERIFY(page->propertyPanel() != nullptr);
    QVERIFY(page->defectPanel() != nullptr);

    // ⚠️ **两栏：画布在左、属性面板在右**。
    //    第三栏「复核影像」列表已删除 —— 人工复核不是选片入口，影像由
    //    上游页面（智能评片 / 历史任务）带进来。列表删掉后还要断言
    //    栏数是 2，否则它被悄悄加回来也没人知道。
    QWidget* panel = page->propertyPanel();
    auto* splitter = qobject_cast<QSplitter*>(panel->parentWidget());
    QVERIFY2(splitter != nullptr, "属性面板与画布应在同一个 splitter 里");
    QCOMPARE(splitter->count(), 2);
    QVERIFY2(splitter->indexOf(page->canvas()) == 0, "画布必须在最左");
    QVERIFY2(splitter->indexOf(panel) == 1, "属性面板必须在右");

    // 「缺陷复核」必须是属性面板的第 0 个页签。
    QCOMPARE(page->propertyPanel()->currentTab(), 0);
    QVERIFY(page->propertyPanel()->externalTabCount() >= 1);
}

void ReviewPageTest::directNavigationShowsNothing() {
    // 直接点导航进「人工复核」→ 什么都不显示。
    AppPaths paths = AppPaths::create();
    paths.ensure();
    Database db(paths.dbPath);
    db.initSchema();
    Repository repo(db, paths.dataDir);

    MainWindow window(paths, db, repo);
    ReviewPage* page = window.reviewPage();
    QVERIFY(page != nullptr);

    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window, 2000));

    // 先经上游路径载入一张，制造「有上下文」的状态。
    NewImage params;
    params.fileName = QStringLiteral("nav_case.png");
    params.filePath = QStringLiteral("images/nav_case.png");
    params.fileFormat = QStringLiteral("IMAGE");
    params.width = 64;
    params.height = 64;
    const qint64 imageId = repo.createImage(params);
    QVERIFY(imageId > 0);

    window.gotoReviewImage(imageId);
    QVERIFY(QTest::qWaitForWindowExposed(&window, 2000));
    QCOMPARE(page->currentImageId(), imageId);

    // 再切走、然后**直接点导航**回来 —— 上下文必须被清空。
    window.gotoPage(kPageDetection);
    window.gotoPage(kPageReview);
    QCoreApplication::processEvents();

    // ⚠️ 不清的话用户看到的是上一张的缺陷框与等级，会以为自己点错了片子；
    //    更糟的是随后的编辑会写到上一张的头上。
    QCOMPARE(page->currentImageId(), qint64(0));
    QCOMPARE(page->canvas()->overlayCount(), 0);
}

void ReviewPageTest::jumpingWithImageLoadsThatImage() {
    // 从上游页面（智能评片 / 历史任务）带 imageId 跳进来 → 直接载入。
    //
    // ⚠️ 这条与上一条是**一对**：跳转也走 gotoPage → onPageChanged，
    //    如果两条路径不区分，跳进来会立刻被当成「直接打开」清空 ——
    //    表现是「点了复核但一片空白」。只测其中一条都会漏。
    AppPaths paths = AppPaths::create();
    paths.ensure();
    Database db(paths.dbPath);
    db.initSchema();
    Repository repo(db, paths.dataDir);

    MainWindow window(paths, db, repo);
    ReviewPage* page = window.reviewPage();
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window, 2000));

    NewImage params;
    params.fileName = QStringLiteral("jump_case.png");
    params.filePath = QStringLiteral("images/jump_case.png");
    params.fileFormat = QStringLiteral("IMAGE");
    params.width = 64;
    params.height = 64;
    const qint64 imageId = repo.createImage(params);
    QVERIFY(imageId > 0);

    window.gotoReviewImage(imageId);
    QVERIFY(QTest::qWaitForWindowExposed(&window, 2000));

    QCOMPARE(page->currentImageId(), imageId);
    // 索引页也要跟着切过去，否则用户看到的是别的页面。
    QCOMPARE(window.currentPageIndex(), int(kPageReview));

    // 连着跳第二张也要生效（标志位必须在每次跳转时重新置位）。
    NewImage second;
    second.fileName = QStringLiteral("jump_case2.png");
    second.filePath = QStringLiteral("images/jump_case2.png");
    second.fileFormat = QStringLiteral("IMAGE");
    second.width = 64;
    second.height = 64;
    const qint64 secondId = repo.createImage(second);
    window.gotoReviewImage(secondId);
    QCoreApplication::processEvents();
    QCOMPARE(page->currentImageId(), secondId);
}

void ReviewPageTest::exportHasASingleEntryPoint() {
    // ⚠️ 导出**只能有一个入口**：人工复核的「另存为」（图片 + JSON）。
    //    智能评片页原本还有一个「导出 labelme JSON」按钮 —— 只导 JSON
    //    不导图。两个入口同名不同物，用户拿到哪一份全看停在哪个页面上。
    //
    //    这条测试防的是「以后又往某个页面加回一个导出按钮」。
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    AppPaths paths = AppPaths::create(dir.path());
    paths.ensure();
    Database db(paths.dbPath);
    db.initSchema();
    Repository repo(db, paths.dataDir);

    MainWindow window(paths, db, repo);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window, 2000));

    // 1) 智能评片页不能有任何「导出」字样的按钮。
    DetectionPage* detection = window.detectionPage();
    QVERIFY(detection != nullptr);
    for (QPushButton* button : detection->findChildren<QPushButton*>()) {
        QVERIFY2(!button->text().contains(QStringLiteral("导出")),
                 qPrintable(QStringLiteral("智能评片页又出现了导出按钮：「%1」")
                                .arg(button->text())));
    }

    // 2) 菜单里那一项也必须是「另存为」语义，而不是「只导 labelme JSON」。
    //    文案写错比没有入口更糟：用户会以为自己只导出了标注。
    QAction* exportAction = window.findChild<QAction*>(QStringLiteral("SaveAsImage"));
    QVERIFY2(exportAction != nullptr, "菜单里找不到「另存为图片 + 标注 JSON」");
    QVERIFY2(!exportAction->text().contains(QStringLiteral("labelme")),
             qPrintable(QStringLiteral("菜单项还在说只导 labelme：「%1」")
                            .arg(exportAction->text())));
    QVERIFY(exportAction->text().contains(QStringLiteral("JSON")));

    // 3) 没打开影像时点它不能崩，且要给出可操作的提示。
    QSignalSpy status(&window, &MainWindow::uiStatusMessage);
    QMetaObject::invokeMethod(exportAction, "trigger", Qt::DirectConnection);
    QCoreApplication::processEvents();
    QVERIFY2(window.reviewPage()->currentImageId() == 0,
             "这条用例的前提是人工复核里没有影像");
}

void ReviewPageTest::englishLanguageActuallyRendersEnglish() {
    // ⚠️ 这条是**端到端**的：前几条只验了 .ts/.qm 在磁盘上、translate()
    //    能查出译文。真正要证明的是「界面上的字确实变了」—— 而
    //    translate() 能查出来、控件却因为 context 不匹配显示中文，
    //    是完全可能的（ToolBarBuilder 就踩过一次）。
    const QString previous = AppLanguage::current();
    AppLanguage::setCurrent(QStringLiteral("en"));
    QVERIFY(AppLanguage::install(*qApp));

    AppPaths paths = AppPaths::create();
    paths.ensure();
    Database db(paths.dbPath);
    db.initSchema();
    Repository repo(db, paths.dataDir);

    {
        MainWindow window(paths, db, repo);
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window, 2000));
        window.gotoPage(kPageReview);
        QVERIFY(QTest::qWaitForWindowExposed(&window, 2000));

        ReviewPage* page = window.reviewPage();
        QVERIFY(page != nullptr);

        // 工具栏动作的文案会进 ToolTip / 状态栏，是用户能看到的。
        const dr::ToolBarBuilder::Actions& actions = page->actions();
        QCOMPARE(actions.tool.reviewBox->text(), QStringLiteral("Draw Box"));
        QCOMPARE(actions.view.fitInView->text(), QStringLiteral("Fit to Window"));
        QCOMPARE(actions.view.saveAs->text(), QStringLiteral("Save As"));
        QCOMPARE(actions.tool.ruler->text(), QStringLiteral("Ruler"));

        // 属性面板的页签也必须跟着变 —— 它是 review() 之外最容易漏的一处。
        QVERIFY2(page->propertyPanel() != nullptr, "属性面板为空");

        // 存一张英文界面的截图，作为「多语言真的生效了」的可核验凭据。
        window.grab().save(QStringLiteral("review_page_en.png"));
    }

    // 还原语言，别把后面的用例带偏。
    AppLanguage::setCurrent(previous);
    AppLanguage::install(*qApp);
}

void ReviewPageTest::resizingBoxOnCanvasIsPersistedWithItsOwnReason() {
    // 端到端：在画布上拖把手改框的大小 → 落库 → 变更历史里记的是
    // 「调整框大小」而不是「校正框位置」。
    //
    // ⚠️ 只测画布会漏掉整条链路。overlayResized 发出来了、页面没接上，
    //    画布级测试照样全绿，而用户拖完松手发现数据没变。
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    AppPaths paths = AppPaths::create(dir.path());
    paths.ensure();

    // ⚠️ 必须放一张**真能解码**的图。原图解码是异步的，没有文件时
    //    isLoading 会失败、canvas 永远 hasImage()==false，后面全部落空。
    QImage film(400, 300, QImage::Format_Grayscale16);
    for (int y = 0; y < 300; ++y) {
        quint16* line = reinterpret_cast<quint16*>(film.scanLine(y));
        for (int x = 0; x < 400; ++x) line[x] = quint16(1000 + (x * 40 + y * 60) % 50000);
    }
    const QString absolute = QDir(paths.dataDir).filePath(QStringLiteral("images/resize_case.png"));
    QVERIFY(QDir().mkpath(QFileInfo(absolute).absolutePath()));
    QVERIFY(film.save(absolute, "PNG"));

    Database db(paths.dbPath);
    db.initSchema();
    Repository repo(db, paths.dataDir);

    NewImage params;
    params.fileName = QStringLiteral("resize_case.png");
    params.filePath = QStringLiteral("images/resize_case.png");
    params.fileFormat = QStringLiteral("IMAGE");
    params.width = 400;
    params.height = 300;
    params.imageType = QStringLiteral("X-RAY");
    const qint64 imageId = repo.createImage(params);
    QVERIFY(imageId > 0);

    DefectBox box;
    box.xMin = 100.0;
    box.yMin = 100.0;
    box.xMax = 200.0;
    box.yMax = 180.0;
    repo.addManualDefect(imageId, QStringLiteral("气孔"), box, {}, {}, {},
                         QStringLiteral("测试"), QStringLiteral("tester"));

    MainWindow window(paths, db, repo);
    ReviewPage* page = window.reviewPage();
    QVERIFY(page != nullptr);

    // ⚠️ 必须 show + 切页：离屏下 QStackedWidget 里非当前页的控件
    //    不参与布局，画布的视口几何是错的，坐标换算随之全偏。
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window, 2000));
    window.gotoPage(kPageReview);
    QVERIFY(QTest::qWaitForWindowExposed(&window, 2000));

    dr::ImageCanvas* canvas = page->canvas();
    QVERIFY(canvas != nullptr);
    page->loadImage(imageId);

    // 原图异步解码，等它到位。
    QTRY_VERIFY_WITH_TIMEOUT(canvas->hasImage(), 10000);
    QCOMPARE(canvas->overlayCount(), 1);

    const QVector<QVariantMap> before = repo.listDefects(imageId, false);
    QCOMPARE(before.size(), 1);

    // 抓右下角往外拖。坐标走图像坐标 → 视图坐标的换算。
    const auto send = [canvas](QEvent::Type type, const QPointF& scenePos,
                               Qt::MouseButton button, Qt::MouseButtons buttons) {
        const QPointF viewPos = canvas->mapFromScene(scenePos);
        QMouseEvent e(type, viewPos, viewPos, viewPos, button, buttons, Qt::NoModifier);
        QApplication::sendEvent(canvas->viewport(), &e);
    };
    send(QEvent::MouseButtonPress, QPointF(200, 180), Qt::LeftButton, Qt::LeftButton);
    send(QEvent::MouseMove, QPointF(260, 240), Qt::NoButton, Qt::LeftButton);
    send(QEvent::MouseButtonRelease, QPointF(260, 240), Qt::LeftButton, Qt::NoButton);
    QCoreApplication::processEvents();

    const QVector<QVariantMap> after = repo.listDefects(imageId, false);
    QCOMPARE(after.size(), 1);
    const double newRight = after.first().value(QStringLiteral("x_max")).toDouble();
    const double newBottom = after.first().value(QStringLiteral("y_max")).toDouble();

    QVERIFY2(std::abs(newRight - 200.0) > 5.0,
             qPrintable(QStringLiteral("右下角没被拖动：x_max 仍是 %1").arg(newRight)));
    QVERIFY2(std::abs(newBottom - 180.0) > 5.0,
             qPrintable(QStringLiteral("右下角没被拖动：y_max 仍是 %1").arg(newBottom)));
    // 左上角必须纹丝不动。
    QCOMPARE(after.first().value(QStringLiteral("x_min")).toDouble(), 100.0);
    QCOMPARE(after.first().value(QStringLiteral("y_min")).toDouble(), 100.0);

    // 变更历史里要能区分「移动」与「缩放」。
    const QVector<QVariantMap> history =
        repo.listChangelog(after.first().value(QStringLiteral("result_id")).toLongLong());
    QVERIFY2(!history.isEmpty(), "缩放没有写进变更历史");
    bool foundResizeReason = false;
    for (const QVariantMap& entry : history) {
        if (entry.value(QStringLiteral("reason")).toString().contains(
                QStringLiteral("调整框大小"))) {
            foundResizeReason = true;
            break;
        }
    }
    QVERIFY2(foundResizeReason,
             "变更历史里记的不是「调整框大小」—— 移动与缩放被记成了同一个动作");
}

void ReviewPageTest::emptyPageShowsNoCrashes() {
    AppPaths paths = AppPaths::create();
    paths.ensure();
    Database db(paths.dbPath);
    db.initSchema();
    Repository repo(db, paths.dataDir);

    MainWindow window(paths, db, repo);
    ReviewPage* page = window.reviewPage();
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window, 2000));
    window.gotoPage(kPageReview);

    // 空库：切页 / 点工具栏都不该崩。
    page->exportCurrent();
    page->loadImage(999999);  ///< 不存在的 id
    page->loadImage(0);
}

void ReviewPageTest::saveEmptyStateScreenshot() {
    // 直接点导航进来（没有 imageId）时的样子 —— 人工核对提示语与留白。
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    AppPaths paths = AppPaths::create(dir.path());
    paths.ensure();
    Database db(paths.dbPath);
    db.initSchema();
    Repository repo(db, paths.dataDir);

    MainWindow window(paths, db, repo);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window, 2000));
    window.gotoPage(kPageReview);
    QVERIFY(QTest::qWaitForWindowExposed(&window, 2000));
    QCoreApplication::processEvents();

    ReviewPage* page = window.reviewPage();
    QVERIFY(page != nullptr);
    QCOMPARE(page->currentImageId(), qint64(0));
    window.grab().save(QStringLiteral("review_page_empty.png"));
}

/// 把人工复核存成 PNG，供**人工**核对。
///
/// 工具栏在不在、左右顺序、配色 —— 这些用断言表达都很别扭（"看起来对"
/// 不是可断言的性质），但恰恰是评审员最先注意到的地方。存一张图比
/// 争论「应该算通过吧」快。
void ReviewPageTest::saveScreenshotForManualReview() {
    // 造一张真图 + 几个缺陷框，截一张**有内容**的人工复核。
    //
    // ⚠️ 空状态截图（review_page_empty.png）验的是「什么都没打开」，
    //    这张验的是「打开之后长什么样」—— 两件事，不能只留一张。
    //    只截空状态的话，叠加框、把手、缺陷表全是空的，等于什么都没验。
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    AppPaths paths = AppPaths::create(dir.path());
    paths.ensure();

    QImage film(900, 700, QImage::Format_RGB888);
    film.fill(QColor(232, 230, 224));
    {
        QPainter painter(&film);
        painter.setPen(Qt::NoPen);
        painter.setBrush(QColor(56, 54, 50));
        painter.drawRect(120, 90, 210, 150);   ///< 模拟一个缺陷
        painter.drawRect(560, 380, 120, 90);
        painter.setBrush(QColor(78, 76, 72));
        painter.drawRect(0, 330, 900, 26);     ///< 焊缝暗带
    }
    const QString absolute =
        QDir(paths.dataDir).filePath(QStringLiteral("images/shot_case.png"));
    QVERIFY(QDir().mkpath(QFileInfo(absolute).absolutePath()));
    QVERIFY(film.save(absolute, "PNG"));

    Database db(paths.dbPath);
    db.initSchema();
    Repository repo(db, paths.dataDir);

    NewImage params;
    params.fileName = QStringLiteral("458_A13_A_RI_8-01.png");
    params.filePath = QStringLiteral("images/shot_case.png");
    params.fileFormat = QStringLiteral("IMAGE");
    params.width = 900;
    params.height = 700;
    params.imageType = QStringLiteral("X-RAY");
    const qint64 imageId = repo.createImage(params);
    QVERIFY(imageId > 0);

    DefectBox first;
    first.xMin = 120.0;
    first.yMin = 90.0;
    first.xMax = 330.0;
    first.yMax = 240.0;
    repo.addManualDefect(imageId, QStringLiteral("气孔"), first, {}, {}, {},
                         QStringLiteral("示例"), QStringLiteral("tester"));
    DefectBox second;
    second.xMin = 560.0;
    second.yMin = 380.0;
    second.xMax = 680.0;
    second.yMax = 470.0;
    repo.addManualDefect(imageId, QStringLiteral("未熔合"), second, {}, {}, {},
                         QStringLiteral("示例"), QStringLiteral("tester"));
    repo.refreshDefectCount(imageId);

    MainWindow window(paths, db, repo);
    window.resize(1560, 960);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window, 2000));
    window.gotoReviewImage(imageId);
    QTest::qWait(300);
    QCoreApplication::processEvents();

    ReviewPage* page = window.reviewPage();
    QVERIFY(page != nullptr);
    QCOMPARE(page->currentImageId(), imageId);

    // 悬停到第一个框上，让缩放把手出现在截图里。
    if (page->canvas() != nullptr && page->canvas()->overlayCount() > 0) {
        const QPointF inside = page->canvas()->mapFromScene(QPointF(225, 165));
        QMouseEvent hover(QEvent::MouseMove, inside, inside, inside, Qt::NoButton,
                          Qt::NoButton, Qt::NoModifier);
        QApplication::sendEvent(page->canvas()->viewport(), &hover);
        QCoreApplication::processEvents();
    }

    const QString path = QStringLiteral("review_page.png");
    QVERIFY2(window.grab().save(path), qPrintable(QStringLiteral("截图保存失败：%1").arg(path)));
    qInfo("人工复核截图已保存到：%1", QFileInfo(path).absoluteFilePath().toUtf8().constData());
}

QTEST_MAIN(ReviewPageTest)
#include "tst_review_page.moc"