#include "ui/pages/settings_page.h"

#include <QAbstractItemView>
#include <QApplication>
#include <QComboBox>
#include <QDesktopServices>
#include <QDir>
#include <QDirIterator>
#include <QEvent>
#include <QMap>
#include <QDoubleSpinBox>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QGroupBox>
#include <QHeaderView>
#include <QHash>
#include <QKeySequence>
#include <QKeySequenceEdit>
#include <QSet>
#include <QFont>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QInputDialog>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QScrollArea>
#include <QSpinBox>
#include <QStackedWidget>
#include <QTableWidget>
#include <QTableWidgetItem>
#include <QUrl>
#include <QVBoxLayout>

#include <initializer_list>

#include "app/config.h"
#include "app/logging.h"
#include "app/paths.h"
#include "app/ui_settings.h"
#include "core/infer.h"
#include "core/rules.h"
#include "db/database.h"
#include "db/repository.h"
#include "dr/ui/Theme.h"
#include "ui/shortcut_manager.h"
#include "ui/main_window.h"
#include "ui/table_utils.h"

namespace weld {
namespace {

constexpr const char* kLogger = "weldinspector.ui.settings";

QString formatBytes(qint64 bytes) {
    if (bytes < 1024) return QStringLiteral("%1 B").arg(bytes);
    if (bytes < 1024 * 1024) return QStringLiteral("%1 KB").arg(double(bytes) / 1024.0, 0, 'f', 1);
    if (bytes < 1024LL * 1024 * 1024)
        return QStringLiteral("%1 MB").arg(double(bytes) / (1024.0 * 1024.0), 0, 'f', 1);
    return QStringLiteral("%1 GB").arg(double(bytes) / (1024.0 * 1024.0 * 1024.0), 0, 'f', 2);
}

/// 目录占用（递归）。
qint64 directorySize(const QString& path) {
    qint64 total = 0;
    QDirIterator it(path, QDir::Files | QDir::NoDotAndDotDot, QDirIterator::Subdirectories);
    while (it.hasNext()) total += QFileInfo(it.next()).size();
    return total;
}

}  // namespace

SettingsPage::SettingsPage(MainWindow* mainWindow)
    : QWidget(mainWindow), mw_(mainWindow) {
    db_ = &mw_->db();
    repo_ = &mw_->repo();
    buildUi();
    reload();
}

void SettingsPage::buildUi() {
    auto* outer = new QVBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);
    outer->setSpacing(0);

    // 顶部：子模块切换按钮行（点击切换，不再把各组纵向铺开）。
    auto* navBar = new QWidget(this);
    auto* navLayout = new QHBoxLayout(navBar);
    navLayout->setContentsMargins(12, 10, 12, 6);
    navLayout->setSpacing(6);
    outer->addWidget(navBar);

    stack_ = new QStackedWidget(this);
    outer->addWidget(stack_, 1);

    /// 建一个子模块：顶部加一个互斥按钮，内容放进「可滚动的子页面」。
    ///
    /// ⚠️ 内容用 QScrollArea 包住 —— 「快捷键」「评定配置与判据」这类页面
    ///    在小屏上会超出高度，纵向铺开时可以整页滚，切页之后必须各自能滚。
    const auto addPage = [this, navBar, navLayout](const QString& title, QWidget* content) {
        auto* button = new QPushButton(title, navBar);
        button->setCheckable(true);
        // 同一父控件下的可勾选按钮互斥，效果等同单选按钮组。
        button->setAutoExclusive(true);
        navLayout->addWidget(button);

        auto* scroll = new QScrollArea(this);
        scroll->setWidgetResizable(true);
        auto* page = new QWidget(scroll);
        auto* pageLayout = new QVBoxLayout(page);
        pageLayout->setContentsMargins(12, 12, 12, 12);
        pageLayout->addWidget(content);
        pageLayout->addStretch(1);
        scroll->setWidget(page);

        stack_->addWidget(scroll);
        const int index = stack_->count() - 1;
        connect(button, &QPushButton::clicked, this,
                [this, index] { stack_->setCurrentIndex(index); });
        return button;
    };

    /// 把多个分组塞进同一个子模块（纵向排开）。用于把原先把七组拆成四组。
    const auto combine = [this](std::initializer_list<QWidget*> boxes) {
        auto* container = new QWidget(this);
        auto* layout = new QVBoxLayout(container);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->setSpacing(12);
        for (QWidget* box : boxes) layout->addWidget(box);
        return container;
    };

    // ---- 运行参数 ----
    auto* runtimeBox = new QGroupBox(QStringLiteral("运行参数"), this);
    auto* runtimeForm = new QFormLayout(runtimeBox);
    editOperator_ = new QLineEdit(runtimeBox);
    runtimeForm->addRow(QStringLiteral("默认操作人"), editOperator_);

    spinConf_ = new QDoubleSpinBox(runtimeBox);
    spinConf_->setRange(0.01, 1.0);
    spinConf_->setSingleStep(0.05);
    spinConf_->setDecimals(2);
    runtimeForm->addRow(QStringLiteral("默认置信度"), spinConf_);

    comboSourceType_ = new QComboBox(runtimeBox);
    comboSourceType_->setEditable(true);
    comboSourceType_->addItems(sourceTypes());
    runtimeForm->addRow(QStringLiteral("默认来源"), comboSourceType_);

    comboImageType_ = new QComboBox(runtimeBox);
    comboImageType_->addItems(imageTypes());
    runtimeForm->addRow(QStringLiteral("默认影像类型"), comboImageType_);

    comboStandard_ = new QComboBox(runtimeBox);
    runtimeForm->addRow(QStringLiteral("默认标准"), comboStandard_);

    comboSettings_ = new QComboBox(runtimeBox);
    runtimeForm->addRow(QStringLiteral("默认评定配置"), comboSettings_);

    auto* saveButton = new QPushButton(QStringLiteral("保存"), runtimeBox);
    connect(saveButton, &QPushButton::clicked, this, &SettingsPage::onSaveRuntime);
    runtimeForm->addRow(QString(), saveButton);

    // ---- 界面 ----
    auto* interfaceBox = new QGroupBox(QStringLiteral("界面"), this);
    auto* interfaceForm = new QFormLayout(interfaceBox);
    interfaceForm->setLabelAlignment(Qt::AlignRight | Qt::AlignVCenter);

    // 界面主题：深色 / 浅色（画布始终纯黑，便于读片）。
    comboTheme_ = new QComboBox(interfaceBox);
    comboTheme_->addItem(QStringLiteral("深色（黑底）"), true);
    comboTheme_->addItem(QStringLiteral("浅色（白底）"), false);
    comboTheme_->setToolTip(QStringLiteral(
        "切换界面配色。图像画布始终为纯黑底 —— 暗环境读片不受影响。"));
    interfaceForm->addRow(QStringLiteral("界面主题"), comboTheme_);
    connect(comboTheme_, &QComboBox::currentIndexChanged, this,
            &SettingsPage::onThemeChanged);

    // 复核界面的滚轮缩放步长。
    spinZoomStep_ = new QSpinBox(interfaceBox);
    spinZoomStep_->setRange(5, 100);
    spinZoomStep_->setSingleStep(5);
    spinZoomStep_->setSuffix(QStringLiteral(" %"));
    spinZoomStep_->setValue(UiSettings::zoomStepPercent());
    spinZoomStep_->setToolTip(
        QStringLiteral("人工复核里鼠标滚轮每一格的缩放幅度（重启前即时生效）"));
    interfaceForm->addRow(QStringLiteral("缩放步长"), spinZoomStep_);
    connect(spinZoomStep_, &QSpinBox::valueChanged, this, &SettingsPage::onZoomStepChanged);

    // ---- 模型管理 ----
    auto* modelBox = new QGroupBox(QStringLiteral("模型管理"), this);
    auto* modelLayout = new QVBoxLayout(modelBox);
    tableModels_ = new QTableWidget(0, 5, modelBox);
    tableModels_->setHorizontalHeaderLabels({QStringLiteral("模型名"), QStringLiteral("版本"),
                                             QStringLiteral("ONNX 路径"), QStringLiteral("类别数"),
                                             QStringLiteral("当前")});
    tableModels_->verticalHeader()->setVisible(false);
    tableModels_->setSelectionBehavior(QAbstractItemView::SelectionBehavior::SelectRows);
    tableModels_->setSelectionMode(QAbstractItemView::SelectionMode::SingleSelection);
    tableModels_->setEditTriggers(QAbstractItemView::EditTrigger::NoEditTriggers);
    modelLayout->addWidget(tableModels_);

    auto* modelButtons = new QHBoxLayout();
    auto* importButton = new QPushButton(QStringLiteral("导入 ONNX"), modelBox);
    auto* reloadButton = new QPushButton(QStringLiteral("重新加载"), modelBox);
    auto* activateButton = new QPushButton(QStringLiteral("设为当前"), modelBox);
    auto* deleteButton = new QPushButton(QStringLiteral("删除"), modelBox);
    connect(importButton, &QPushButton::clicked, this, &SettingsPage::onImportModel);
    connect(reloadButton, &QPushButton::clicked, this, &SettingsPage::onReloadModel);
    connect(activateButton, &QPushButton::clicked, this, &SettingsPage::onSetActiveModel);
    connect(deleteButton, &QPushButton::clicked, this, &SettingsPage::onDeleteModel);
    modelButtons->addWidget(importButton);
    modelButtons->addWidget(reloadButton);
    modelButtons->addWidget(activateButton);
    modelButtons->addWidget(deleteButton);
    modelButtons->addStretch(1);
    modelLayout->addLayout(modelButtons);

    // ---- 缺陷类别 ----
    auto* classBox = new QGroupBox(QStringLiteral("缺陷类别"), this);
    auto* classLayout = new QVBoxLayout(classBox);
    tableDefectClasses_ = new QTableWidget(0, 4, classBox);
    tableDefectClasses_->setHorizontalHeaderLabels({QStringLiteral("名称（不可改）"),
                                                    QStringLiteral("编码"),
                                                    QStringLiteral("形状"),
                                                    QStringLiteral("缺省严重度")});
    tableDefectClasses_->verticalHeader()->setVisible(false);
    tableDefectClasses_->setEditTriggers(QAbstractItemView::EditTrigger::NoEditTriggers);
    classLayout->addWidget(tableDefectClasses_);
    auto* classButton = new QPushButton(QStringLiteral("编辑选中类别"), classBox);
    connect(classButton, &QPushButton::clicked, this, &SettingsPage::onEditDefectClass);
    classLayout->addWidget(classButton);

    // ---- 评定配置与判据 ----
    auto* ruleBox = new QGroupBox(QStringLiteral("评定配置与判据"), this);
    auto* ruleLayout = new QVBoxLayout(ruleBox);
    auto* settingRow = new QHBoxLayout();
    settingRow->addWidget(new QLabel(QStringLiteral("评定配置"), ruleBox));
    comboEvaluationSetting_ = new QComboBox(ruleBox);
    connect(comboEvaluationSetting_, &QComboBox::currentIndexChanged, this,
            &SettingsPage::reloadRules);
    settingRow->addWidget(comboEvaluationSetting_, 1);
    auto* addSetting = new QPushButton(QStringLiteral("新增"), ruleBox);
    auto* delSetting = new QPushButton(QStringLiteral("删除"), ruleBox);
    connect(addSetting, &QPushButton::clicked, this, &SettingsPage::onAddEvaluationSetting);
    connect(delSetting, &QPushButton::clicked, this, &SettingsPage::onDeleteEvaluationSetting);
    settingRow->addWidget(addSetting);
    settingRow->addWidget(delSetting);
    ruleLayout->addLayout(settingRow);

    tableRules_ = new QTableWidget(0, 6, ruleBox);
    tableRules_->setHorizontalHeaderLabels({QStringLiteral("类别"), QStringLiteral("指标"),
                                            QStringLiteral("比较"), QStringLiteral("阈值"),
                                            QStringLiteral("严重度"), QStringLiteral("超标")});
    tableRules_->verticalHeader()->setVisible(false);
    tableRules_->setEditTriggers(QAbstractItemView::EditTrigger::NoEditTriggers);
    ruleLayout->addWidget(tableRules_);
    auto* ruleButtons = new QHBoxLayout();
    auto* addRule = new QPushButton(QStringLiteral("新增判据"), ruleBox);
    auto* delRule = new QPushButton(QStringLiteral("删除判据"), ruleBox);
    connect(addRule, &QPushButton::clicked, this, &SettingsPage::onAddRule);
    connect(delRule, &QPushButton::clicked, this, &SettingsPage::onDeleteRule);
    ruleButtons->addWidget(addRule);
    ruleButtons->addWidget(delRule);
    ruleButtons->addStretch(1);
    ruleLayout->addLayout(ruleButtons);

    // ---- 快捷键 ----
    auto* shortcutBox = new QGroupBox(QStringLiteral("快捷键"), this);
    auto* shortcutLayout = new QVBoxLayout(shortcutBox);
    auto* shortcutHint = new QLabel(
        QStringLiteral("点一下「快捷键」列里的输入框，然后直接按要用的组合键即可录制；\n"
                       "框右侧的 ✕ 清除绑定。\n"
                       "Esc、空格、方向键等被保留为系统的退路，不允许改动。"),
        shortcutBox);
    shortcutHint->setWordWrap(true);
    shortcutLayout->addWidget(shortcutHint);

    tableShortcuts_ = new QTableWidget(0, 2, shortcutBox);
    tableShortcuts_->setHorizontalHeaderLabels({QStringLiteral("功能"), QStringLiteral("快捷键")});
    // ⚠️ 两列都设成 Interactive（可拖动）。真正的宽度由
    //    fitColumnsToContent() 按「内容 + 填满」自适应分配（见 reloadShortcuts）。
    tableShortcuts_->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Interactive);
    tableShortcuts_->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Interactive);
    tableShortcuts_->verticalHeader()->setVisible(false);
    tableShortcuts_->setMinimumHeight(260);
    shortcutLayout->addWidget(tableShortcuts_);

    labelShortcutStatus_ = new QLabel(shortcutBox);
    labelShortcutStatus_->setWordWrap(true);
    shortcutLayout->addWidget(labelShortcutStatus_);

    auto* shortcutButtons = new QHBoxLayout;
    auto* resetShortcuts = new QPushButton(QStringLiteral("恢复全部默认"), shortcutBox);
    connect(resetShortcuts, &QPushButton::clicked, this, &SettingsPage::onResetShortcuts);
    shortcutButtons->addWidget(resetShortcuts);
    shortcutButtons->addStretch(1);
    shortcutLayout->addLayout(shortcutButtons);

    // ---- 数据 ----
    auto* dataBox = new QGroupBox(QStringLiteral("数据"), this);
    auto* dataLayout = new QVBoxLayout(dataBox);
    labelStats_ = new QLabel(dataBox);
    labelStats_->setTextInteractionFlags(Qt::TextInteractionFlag::TextSelectableByMouse);
    dataLayout->addWidget(labelStats_);
    auto* dataButtons = new QHBoxLayout;
    auto* openData = new QPushButton(QStringLiteral("打开数据目录"), dataBox);
    connect(openData, &QPushButton::clicked, this, &SettingsPage::onOpenDataDir);
    auto* changeData = new QPushButton(QStringLiteral("更改数据目录…"), dataBox);
    changeData->setToolTip(QStringLiteral(
        "更改数据存放位置，并把现有数据一起移动过去。\n"
        "库里存的是相对路径，所以数据库记录不受影响；移动后需重启程序。"));
    connect(changeData, &QPushButton::clicked, this, &SettingsPage::onChangeDataDir);
    dataButtons->addWidget(openData);
    dataButtons->addWidget(changeData);
    dataButtons->addStretch(1);
    dataLayout->addLayout(dataButtons);

    // ---- 组装成四个子模块 ----
    // 顺序：参数、标准、数据、界面。
    //   参数  = 运行参数 + 模型管理
    //   标准  = 缺陷类别 + 评定判据
    //   数据  = 数据统计 / 目录
    //   界面  = 界面主题 / 缩放 + 快捷键
    QPushButton* firstButton =
        addPage(QStringLiteral("参数"), combine({runtimeBox, modelBox}));
    addPage(QStringLiteral("标准"), combine({classBox, ruleBox}));
    addPage(QStringLiteral("数据"), dataBox);
    addPage(QStringLiteral("界面"), combine({interfaceBox, shortcutBox}));

    // 默认停在第一页。
    if (firstButton != nullptr) firstButton->setChecked(true);
    stack_->setCurrentIndex(0);

    // 四张表列宽自适应：viewport 尺寸/可见性变化时重跑「内容为主 + 填满剩余」。
    autoFitTables_ = {tableModels_, tableDefectClasses_, tableRules_, tableShortcuts_};
    for (QTableWidget* table : autoFitTables_) {
        if (table == nullptr) continue;
        table->viewport()->installEventFilter(this);
    }
}

void SettingsPage::reload() {
    reloadRuntime();
    reloadInterface();
    reloadShortcuts();
    reloadModels();
    reloadDefectClasses();
    reloadEvaluationSettings();
    reloadRules();
    reloadDataStats();
}

bool SettingsPage::eventFilter(QObject* watched, QEvent* event) {
    // 表格尺寸 / 可见性变化时重跑自适应列宽。
    // ⚠️ 只在 Resize / Show 上做：列分隔线拖动改的是 section 宽度、不是
    //    widget 尺寸，不会触发 resize —— 用户手动拖的结果因此不会被立刻冲掉
    //    （下一次窗口尺寸变化或 reload 时才按内容重排）。
    if (event->type() == QEvent::Resize || event->type() == QEvent::Show) {
        for (QTableWidget* table : autoFitTables_) {
            if (table != nullptr && table->viewport() == watched) {
                fitColumnsToContent(table, 60);
                break;
            }
        }
    }
    return QWidget::eventFilter(watched, event);
}

// ---- 运行参数 ----------------------------------------------------------

void SettingsPage::reloadRuntime() {
    editOperator_->setText(db_->getSetting(QString::fromLatin1(kKeyOperator)).toString());
    spinConf_->setValue(db_->getSetting(QString::fromLatin1(kKeyConfThreshold), 0.25).toDouble());

    const QString source = db_->getSetting(QString::fromLatin1(kKeySourceType)).toString();
    const int sourceIndex = comboSourceType_->findText(source);
    if (sourceIndex >= 0)
        comboSourceType_->setCurrentIndex(sourceIndex);
    else
        comboSourceType_->setCurrentText(source);

    const QString imageType = db_->getSetting(QString::fromLatin1(kKeyImageType)).toString();
    const int typeIndex = comboImageType_->findText(imageType);
    if (typeIndex >= 0) comboImageType_->setCurrentIndex(typeIndex);

    // 标准 / 评定配置下拉
    const QString wantedStandard = db_->getSetting(QString::fromLatin1(kKeyStandardNo)).toString();
    comboStandard_->clear();
    comboStandard_->addItem(QStringLiteral("（不指定）"), QString());
    for (const QVariantMap& standard : repo_->listStandards()) {
        comboStandard_->addItem(
            QStringLiteral("%1 %2")
                .arg(standard.value(QStringLiteral("standard_no")).toString(),
                     standard.value(QStringLiteral("standard_name")).toString()),
            standard.value(QStringLiteral("standard_no")).toString());
    }
    const int standardIndex = comboStandard_->findData(wantedStandard);
    if (standardIndex >= 0) comboStandard_->setCurrentIndex(standardIndex);

    const qint64 wantedSettings = db_->getSetting(QString::fromLatin1(kKeySettingsId), 0).toLongLong();
    comboSettings_->clear();
    comboSettings_->addItem(QStringLiteral("（不指定）"), QVariant());
    for (const QVariantMap& setting : repo_->listSettings())
        comboSettings_->addItem(
            QStringLiteral("%1 - %2")
                .arg(setting.value(QStringLiteral("evaluation_level")).toString(),
                     setting.value(QStringLiteral("exposure_method")).toString()),
            setting.value(QStringLiteral("id")));
    const int settingsIndex = comboSettings_->findData(QVariant(wantedSettings));
    if (settingsIndex >= 0) comboSettings_->setCurrentIndex(settingsIndex);
}

void SettingsPage::reloadInterface() {
    if (comboTheme_ != nullptr) {
        const QSignalBlocker blocker(comboTheme_);
        const int themeIndex = comboTheme_->findData(UiSettings::darkTheme());
        if (themeIndex >= 0) comboTheme_->setCurrentIndex(themeIndex);
    }
    if (spinZoomStep_ != nullptr) {
        const QSignalBlocker blocker(spinZoomStep_);
        spinZoomStep_->setValue(UiSettings::zoomStepPercent());
    }
}

void SettingsPage::onZoomStepChanged(int percent) {
    UiSettings::setZoomStepPercent(percent);
    // 实时套到人工复核的画布上（不用重启）。
    emit zoomStepChanged(percent);
}

void SettingsPage::onThemeChanged() {
    if (comboTheme_ == nullptr) return;
    const bool dark = comboTheme_->currentData().toBool();
    if (dark == UiSettings::darkTheme()) return;
    UiSettings::setDarkTheme(dark);

    if (QApplication* app = qobject_cast<QApplication*>(QCoreApplication::instance())) {
        dr::Theme::apply(*app, dark);
    }
    // ⚠️ 图标颜色是构建期烘进 QPixmap 的，必须重画，否则深色线条图标
    //    落在浅底上会糊成一片。
    if (mw_ != nullptr) mw_->refreshToolbarIcons();
    // 快捷键表里有直接用 Theme 颜色画的冲突高亮，重新渲染一遍。
    reloadShortcuts();

    Logger::instance().app(QStringLiteral("INFO"), QLatin1String(kLogger),
                           QStringLiteral("界面主题改为 %1")
                               .arg(dark ? QStringLiteral("深色") : QStringLiteral("浅色")));
}

void SettingsPage::onSaveRuntime() {
    db_->setSetting(QString::fromLatin1(kKeyOperator), editOperator_->text().trimmed());
    db_->setSetting(QString::fromLatin1(kKeyConfThreshold), spinConf_->value());
    db_->setSetting(QString::fromLatin1(kKeySourceType), comboSourceType_->currentText().trimmed());
    db_->setSetting(QString::fromLatin1(kKeyImageType), comboImageType_->currentText());
    db_->setSetting(QString::fromLatin1(kKeyStandardNo), comboStandard_->currentData().toString());
    const QVariant settingsId = comboSettings_->currentData();
    db_->setSetting(QString::fromLatin1(kKeySettingsId),
                    settingsId.isValid() && !settingsId.toString().isEmpty()
                        ? settingsId.toLongLong()
                        : 0);

    Logger::instance().app(QStringLiteral("INFO"), QLatin1String(kLogger),
                           QStringLiteral("保存运行参数 操作人=%1 阈值=%2")
                               .arg(editOperator_->text().trimmed())
                               .arg(spinConf_->value(), 0, 'f', 2));
    QMessageBox::information(this, QStringLiteral("已保存"), QStringLiteral("运行参数已保存。"));
}

// ---- 模型管理 ----------------------------------------------------------

void SettingsPage::reloadModels() {
    const QVector<QVariantMap> models = repo_->listModels();
    tableModels_->setRowCount(models.size());
    for (int row = 0; row < models.size(); ++row) {
        const QVariantMap& model = models.at(row);
        const bool active = model.value(QStringLiteral("is_active")).toInt() == 1;
        auto makeItem = [active](const QString& text) -> QTableWidgetItem* {
            auto* item = new QTableWidgetItem(text);
            if (active) {
                item->setForeground(QBrush(QColor(QStringLiteral("#67c23a"))));
                QFont font = item->font();
                font.setBold(true);
                item->setFont(font);
            }
            return item;
        };
        tableModels_->setItem(row, 0, makeItem(model.value(QStringLiteral("model_name")).toString()));
        tableModels_->setItem(row, 1, makeItem(model.value(QStringLiteral("version")).toString()));
        tableModels_->setItem(row, 2, makeItem(model.value(QStringLiteral("onnx_path")).toString()));
        tableModels_->setItem(row, 3, makeItem(QString::number(model.value(QStringLiteral("class_names")).toStringList().size())));
        tableModels_->setItem(row, 4, makeItem(active ? QStringLiteral("✓") : QString()));
    }
    fitColumnsToContent(tableModels_, 60);
}

void SettingsPage::onImportModel() {
    const QString path = QFileDialog::getOpenFileName(
        this, QStringLiteral("选择 ONNX 模型"), mw_->paths().modelsDir,
        QStringLiteral("ONNX (*.onnx)"));
    if (path.isEmpty()) return;

    // 复制进 models/ —— 程序目录可能是只读的（Program Files / /opt）。
    QDir().mkpath(mw_->paths().modelsDir);
    const QString target =
        mw_->paths().modelsDir + QLatin1Char('/') + QFileInfo(path).fileName();
    if (QFileInfo(target) != QFileInfo(path)) {
        if (QFile::exists(target) && !QFile::remove(target)) {
            QMessageBox::critical(this, QStringLiteral("导入失败"),
                                  QStringLiteral("无法覆盖 %1").arg(target));
            return;
        }
        if (!QFile::copy(path, target)) {
            QMessageBox::critical(this, QStringLiteral("导入失败"),
                                  QStringLiteral("复制到 models/ 失败。"));
            return;
        }
    }

    // sidecar（.json 类别名）必须一起复制，否则推理结果是未知类别。
    const QString sourceSidecar =
        QFileInfo(path).absolutePath() + QLatin1Char('/') +
        QFileInfo(path).completeBaseName() + QStringLiteral(".json");
    const QString targetSidecar =
        mw_->paths().modelsDir + QLatin1Char('/') +
        QFileInfo(target).completeBaseName() + QStringLiteral(".json");
    if (QFileInfo::exists(sourceSidecar) && !QFileInfo::exists(targetSidecar))
        QFile::copy(sourceSidecar, targetSidecar);

    QStringList classNames;
    {
        QFile sidecar(targetSidecar);
        if (sidecar.open(QIODevice::ReadOnly)) {
            const QJsonDocument doc = QJsonDocument::fromJson(sidecar.readAll());
            for (const QJsonValue& value :
                 doc.object().value(QStringLiteral("class_names")).toArray())
                classNames << value.toString();
        }
    }
    if (classNames.isEmpty()) {
        QMessageBox::warning(
            this, QStringLiteral("缺少类别名"),
            QStringLiteral("没有找到 %1.json sidecar，推理结果会是未知类别。"
                           "请用 scripts/export_onnx.py 重新导出模型。")
                .arg(QFileInfo(target).completeBaseName()));
    }

    try {
        const qint64 modelId = repo_->registerModel(
            QFileInfo(target).completeBaseName(), QStringLiteral("1.0.0"),
            QFileInfo(target).fileName(), classNames, QString(), 0.25, 0.45, 0.001, 100,
            std::nullopt, /*isActive=*/true);
        repo_->setActiveModel(modelId);
        db_->setSetting(QString::fromLatin1(kKeyOnnxPath), QFileInfo(target).fileName());
        repo_->syncDefectClasses(classNames);
    } catch (const std::exception& error) {
        QMessageBox::critical(this, QStringLiteral("导入失败"),
                              QString::fromUtf8(error.what()));
        return;
    }

    // 热加载：装完就能用，不必重启。
    QString message;
    if (mw_->loadDetector(target, &message)) {
        QMessageBox::information(this, QStringLiteral("导入成功"),
                                 QStringLiteral("模型已导入并加载（%1 个类别）。").arg(classNames.size()));
    } else {
        QMessageBox::warning(this, QStringLiteral("导入成功但加载失败"), message);
    }
    reloadModels();
}

void SettingsPage::onReloadModel() {
    if (!mw_->isModelReady()) {
        QMessageBox::warning(this, QStringLiteral("无模型"), QStringLiteral("当前没有已加载的模型。"));
        return;
    }
    QString message;
    if (mw_->loadDetector(mw_->detector()->onnxPath(), &message))
        QMessageBox::information(this, QStringLiteral("重新加载"), message);
    else
        QMessageBox::critical(this, QStringLiteral("重新加载失败"), message);
}

void SettingsPage::onSetActiveModel() {
    const int row = tableModels_->currentRow();
    if (row < 0) {
        QMessageBox::information(this, QStringLiteral("提示"), QStringLiteral("请先选择一个模型。"));
        return;
    }
    const QString name = tableModels_->item(row, 0)->text();
    const QString version = tableModels_->item(row, 1)->text();
    for (const QVariantMap& model : repo_->listModels()) {
        if (model.value(QStringLiteral("model_name")).toString() == name &&
            model.value(QStringLiteral("version")).toString() == version) {
            repo_->setActiveModel(model.value(QStringLiteral("model_id")).toLongLong());
            break;
        }
    }
    reloadModels();
}

void SettingsPage::onDeleteModel() {
    const int row = tableModels_->currentRow();
    if (row < 0) {
        QMessageBox::information(this, QStringLiteral("提示"), QStringLiteral("请先选择一个模型。"));
        return;
    }
    if (QMessageBox::question(this, QStringLiteral("确认删除"),
                              QStringLiteral("从注册表删除该模型？磁盘上的 .onnx 不会被删除。")) !=
        QMessageBox::StandardButton::Yes)
        return;

    const QString name = tableModels_->item(row, 0)->text();
    const QString version = tableModels_->item(row, 1)->text();
    for (const QVariantMap& model : repo_->listModels()) {
        if (model.value(QStringLiteral("model_name")).toString() == name &&
            model.value(QStringLiteral("version")).toString() == version) {
            repo_->deleteModel(model.value(QStringLiteral("model_id")).toLongLong());
            break;
        }
    }
    reloadModels();
}

// ---- 缺陷类别 ----------------------------------------------------------

void SettingsPage::reloadDefectClasses() {
    const QVector<QVariantMap> classes = repo_->listDefectClasses(/*onlyEnabled=*/false);
    tableDefectClasses_->setRowCount(classes.size());
    for (int row = 0; row < classes.size(); ++row) {
        const QVariantMap& entry = classes.at(row);
        // name 是**不可改**的：它必须与模型 class_names 逐字一致，
        // 推理结果就是靠名字反查 class_id 的。
        auto* nameItem = new QTableWidgetItem(entry.value(QStringLiteral("name")).toString());
        nameItem->setFlags(nameItem->flags() & ~Qt::ItemFlag::ItemIsEditable);
        tableDefectClasses_->setItem(row, 0, nameItem);
        tableDefectClasses_->setItem(
            row, 1, new QTableWidgetItem(entry.value(QStringLiteral("code")).toString()));
        tableDefectClasses_->setItem(
            row, 2,
            new QTableWidgetItem(shapeLabel(entry.value(QStringLiteral("shape_type")).toString())));
        const QVariant severity = entry.value(QStringLiteral("severity_default"));
        tableDefectClasses_->setItem(
            row, 3, new QTableWidgetItem(severity.isValid() && !severity.isNull()
                                              ? QString::number(severity.toInt())
                                              : QStringLiteral("-")));
    }
    fitColumnsToContent(tableDefectClasses_, 60);
}

void SettingsPage::onEditDefectClass() {
    const int row = tableDefectClasses_->currentRow();
    if (row < 0) {
        QMessageBox::information(this, QStringLiteral("提示"), QStringLiteral("请先选择一个类别。"));
        return;
    }
    const QVector<QVariantMap> classes = repo_->listDefectClasses(false);
    if (row >= classes.size()) return;
    const QVariantMap entry = classes.at(row);

    // name 不可改：它必须与模型逐字一致，改了就反查不到 class_id。
    bool ok = false;
    const QString code = QInputDialog::getText(
        this, QStringLiteral("编辑缺陷类别"),
        QStringLiteral("名称：%1\n编码：").arg(entry.value(QStringLiteral("name")).toString()),
        QLineEdit::Normal, entry.value(QStringLiteral("code")).toString(), &ok);
    if (!ok || code.isEmpty()) return;

    const QStringList shapes = {QString::fromLatin1(kShapePoint),
                                QString::fromLatin1(kShapeLine),
                                QString::fromLatin1(kShapeArea)};
    // getItem 的「当前项」是**索引**，不是文本。
    const QString currentShape = entry.value(QStringLiteral("shape_type")).toString();
    const int currentShapeIndex = qMax(0, shapes.indexOf(currentShape));
    const QString shape = QInputDialog::getItem(
        this, QStringLiteral("形状"),
        QStringLiteral("选择形状类型（决定用长度还是面积作主要度量）"), shapes,
        currentShapeIndex, /*editable=*/false, &ok);
    if (!ok) return;

    const int severity = QInputDialog::getInt(this, QStringLiteral("缺省严重度"),
                                              QStringLiteral("缺省严重度（1 最严重，0 表示不定级）"),
                                              entry.value(QStringLiteral("severity_default")).isValid()
                                                  ? entry.value(QStringLiteral("severity_default")).toInt()
                                                  : 0,
                                              0, 4);
    if (severity == 0) {
        QMessageBox::information(
            this, QStringLiteral("未改动"),
            QStringLiteral("缺省严重度不能为 0 —— 0 会被当成「1 级（最严重）」。"
                           "留空请直接取消。"));
        return;
    }

    try {
        repo_->updateDefectClass(entry.value(QStringLiteral("class_id")).toLongLong(),
                                 QVariantMap{{QStringLiteral("code"), code},
                                             {QStringLiteral("shape_type"), shape},
                                             {QStringLiteral("severity_default"), severity}});
    } catch (const std::exception& error) {
        QMessageBox::critical(this, QStringLiteral("保存失败"), QString::fromUtf8(error.what()));
        return;
    }
    reloadDefectClasses();
}

// ---- 评定配置与判据 --------------------------------------------------

void SettingsPage::reloadEvaluationSettings() {
    const qint64 previous = comboEvaluationSetting_->currentData().toLongLong();
    const QVector<QVariantMap> settings = repo_->listSettings();
    comboEvaluationSetting_->clear();
    for (const QVariantMap& setting : settings) {
        comboEvaluationSetting_->addItem(
            QStringLiteral("%1 - %2 - %3")
                .arg(setting.value(QStringLiteral("evaluation_level")).toString(),
                     setting.value(QStringLiteral("exposure_method")).toString(),
                     setting.value(QStringLiteral("workpiece_type")).toString()),
            setting.value(QStringLiteral("id")));
    }
    const int index = comboEvaluationSetting_->findData(QVariant(previous));
    if (index >= 0) comboEvaluationSetting_->setCurrentIndex(index);
}

void SettingsPage::reloadRules() {
    const qint64 settingsId = comboEvaluationSetting_->currentData().toLongLong();
    // listRules() 返回数据库行（QVariantMap），不是强类型的 Rule ——
    // 强类型只给 judgeImage 用。界面这里按列名取值即可。
    const QVector<QVariantMap> rules = settingsId > 0 ? repo_->listRules(settingsId)
                                                       : QVector<QVariantMap>();

    QHash<qint64, QString> classNames;
    for (const QVariantMap& entry : repo_->listDefectClasses(false))
        classNames.insert(entry.value(QStringLiteral("class_id")).toLongLong(),
                          entry.value(QStringLiteral("name")).toString());

    tableRules_->setRowCount(rules.size());
    for (int row = 0; row < rules.size(); ++row) {
        const QVariantMap& rule = rules.at(row);
        // class_id 为空 ⇒ 该判据适用于全部类别（不是「类别 0」）。
        const QVariant classId = rule.value(QStringLiteral("class_id"));
        const QString classLabel =
            classId.isValid() && !classId.isNull()
                ? classNames.value(classId.toLongLong(),
                                   QStringLiteral("#%1").arg(classId.toLongLong()))
                : QStringLiteral("（全部）");
        const QVariant severity = rule.value(QStringLiteral("severity_level"));
        tableRules_->setItem(row, 0, new QTableWidgetItem(classLabel));
        tableRules_->setItem(row, 1,
                             new QTableWidgetItem(metricLabel(rule.value(QStringLiteral("metric")).toString())));
        tableRules_->setItem(row, 2,
                             new QTableWidgetItem(rule.value(QStringLiteral("operator")).toString()));
        tableRules_->setItem(row, 3,
                             new QTableWidgetItem(QString::number(rule.value(QStringLiteral("threshold")).toDouble())));
        tableRules_->setItem(row, 4,
                             new QTableWidgetItem(severity.isValid() && !severity.isNull()
                                                      ? QString::number(severity.toInt())
                                                      : QStringLiteral("-")));
        tableRules_->setItem(row, 5,
                             new QTableWidgetItem(rule.value(QStringLiteral("is_over_limit")).toInt() != 0
                                                      ? QStringLiteral("是")
                                                      : QStringLiteral("否")));
    }
    fitColumnsToContent(tableRules_, 60);
}

void SettingsPage::onAddEvaluationSetting() {
    bool ok = false;
    const QString level = QInputDialog::getItem(
        this, QStringLiteral("新增评定配置"), QStringLiteral("评定级别"),
        {QStringLiteral("Ⅰ级"), QStringLiteral("Ⅱ级"), QStringLiteral("Ⅲ级")},
        /*current=*/0, /*editable=*/false, &ok);
    if (!ok) return;

    const QString exposure = QInputDialog::getItem(
        this, QStringLiteral("新增评定配置"), QStringLiteral("透照方式"),
        {QStringLiteral("单壁单影"), QStringLiteral("双壁单影"), QStringLiteral("双壁双影")},
        /*current=*/0, /*editable=*/false, &ok);
    if (!ok) return;

    try {
        repo_->saveSettings(QVariantMap{{QStringLiteral("evaluation_level"), level},
                                       {QStringLiteral("exposure_method"), exposure},
                                       {QStringLiteral("workpiece_type"),
                                        QStringLiteral("管道环焊缝")},
                                       {QStringLiteral("material"), QStringLiteral("碳钢")},
                                       {QStringLiteral("standard_no"),
                                        QStringLiteral("SY/T 4109-2020")},
                                       {QStringLiteral("is_active"), 1}});
    } catch (const std::exception& error) {
        QMessageBox::critical(this, QStringLiteral("新增失败"), QString::fromUtf8(error.what()));
        return;
    }
    reloadEvaluationSettings();
}

void SettingsPage::onDeleteEvaluationSetting() {
    const qint64 settingsId = comboEvaluationSetting_->currentData().toLongLong();
    if (settingsId <= 0) return;
    if (QMessageBox::question(this, QStringLiteral("确认删除"),
                              QStringLiteral("删除该评定配置？它名下的判据会一并删除"
                                             "（schema 里有 ON DELETE CASCADE）。")) !=
        QMessageBox::StandardButton::Yes)
        return;
    try {
        repo_->deleteSettings(settingsId);
    } catch (const std::exception& error) {
        QMessageBox::critical(this, QStringLiteral("删除失败"), QString::fromUtf8(error.what()));
        return;
    }
    reloadEvaluationSettings();
}

void SettingsPage::onAddRule() {
    const qint64 settingsId = comboEvaluationSetting_->currentData().toLongLong();
    if (settingsId <= 0) {
        QMessageBox::information(this, QStringLiteral("提示"),
                                 QStringLiteral("请先选择一份评定配置。"));
        return;
    }
    bool ok = false;
    const QString metric = QInputDialog::getItem(
        this, QStringLiteral("新增判据"), QStringLiteral("指标"), allMetrics(),
        /*current=*/allMetrics().indexOf(QString::fromLatin1(kMetricLength)),
        /*editable=*/false, &ok);
    if (!ok || metric.isEmpty()) return;

    const QString op = QInputDialog::getItem(
        this, QStringLiteral("新增判据"), QStringLiteral("比较符"),
        {QStringLiteral(">"), QStringLiteral(">="), QStringLiteral("<"), QStringLiteral("<=")},
        /*current=*/0, /*editable=*/false, &ok);
    if (!ok) return;

    const double threshold =
        QInputDialog::getDouble(this, QStringLiteral("新增判据"), QStringLiteral("阈值"),
                                0.0, 0.0, 1e9, 3, &ok);
    if (!ok) return;

    const int severity = QInputDialog::getInt(
        this, QStringLiteral("新增判据"),
        QStringLiteral("命中后的严重度（1 最严重，0 表示未定级）"), 4, 0, 4, 1, &ok);
    if (!ok) return;
    if (severity == 0) {
        QMessageBox::information(
            this, QStringLiteral("未添加"),
            QStringLiteral("严重度不能为 0 —— 0 会被当成「1 级（最严重）」。"));
        return;
    }

    try {
        repo_->saveRule(QVariantMap{{QStringLiteral("settings_id"), settingsId},
                                    {QStringLiteral("class_id"), QVariant()},
                                    {QStringLiteral("metric"), metric},
                                    {QStringLiteral("operator"), op},
                                    {QStringLiteral("threshold"), threshold},
                                    {QStringLiteral("severity_level"), severity},
                                    {QStringLiteral("is_over_limit"), 1}});
    } catch (const std::exception& error) {
        QMessageBox::critical(this, QStringLiteral("新增失败"), QString::fromUtf8(error.what()));
        return;
    }
    reloadRules();
}

void SettingsPage::onDeleteRule() {
    const int row = tableRules_->currentRow();
    // ⚠️ Repository::listRules() 返回 QVector<QVariantMap>（数据库行），
    //    不是 QVector<Rule> —— 强类型版本只给 judgeImage 用。
    const qint64 currentSettings = comboEvaluationSetting_->currentData().toLongLong();
    const QVector<QVariantMap> rules = currentSettings > 0
                                           ? repo_->listRules(currentSettings)
                                           : QVector<QVariantMap>();
    if (row < 0 || row >= rules.size()) {
        QMessageBox::information(this, QStringLiteral("提示"), QStringLiteral("请先选择一条判据。"));
        return;
    }
    try {
        repo_->deleteRule(rules.at(row).value(QStringLiteral("rule_id")).toLongLong());
    } catch (const std::exception& error) {
        QMessageBox::critical(this, QStringLiteral("删除失败"), QString::fromUtf8(error.what()));
        return;
    }
    reloadRules();
}

// ---- 数据 -------------------------------------------------------------

void SettingsPage::reloadShortcuts() {
    if (tableShortcuts_ == nullptr || mw_ == nullptr || mw_->shortcuts() == nullptr) return;
    // ⚠️ 重建表格会改单元格，必须挡住信号 —— 否则「程序性改动 → 触发信号
    //    → 又改单元格」成环。重入闸与信号闸两道都留着。
    //
    //    历史：这套表格曾经用「改单元格文本」当编辑入口，而
    //    refreshShortcutConflicts() 又会改单元格**样式** —— 样式改动同样发
    //    cellChanged，于是 改样式 → 槽 → 改样式 → … 无限递归到栈溢出，
    //    点一下「设置」就闪退。现在编辑走 QKeySequenceEdit 的
    //    keySequenceChanged，渲染只管渲染，两条路不再互相触发。
    if (updatingShortcuts_) return;
    const QSignalBlocker blocker(tableShortcuts_);

    ShortcutManager* manager = mw_->shortcuts();

    // ⚠️ 必须先清空**控件**再清行。setRowCount(0) 不会删除 setCellWidget
    //    装进去的控件 —— 它们会作为表格的子控件一直留着，反复切换页面时
    //    越积越多，而且旧控件上还挂着指向已失效行的 lambda。
    for (int row = 0; row < tableShortcuts_->rowCount(); ++row) {
        if (QWidget* widget = tableShortcuts_->cellWidget(row, 1)) {
            tableShortcuts_->removeCellWidget(row, 1);
            widget->deleteLater();
        }
    }
    tableShortcuts_->setRowCount(0);

    const QStringList ids = manager->actionIds();
    tableShortcuts_->setRowCount(ids.size());

    for (int row = 0; row < ids.size(); ++row) {
        const QString id = ids.at(row);

        auto* nameItem = new QTableWidgetItem(manager->displayName(id));
        nameItem->setFlags(nameItem->flags() & ~Qt::ItemIsEditable);
        nameItem->setData(Qt::UserRole, id);
        tableShortcuts_->setItem(row, 0, nameItem);

        if (manager->isCustomizable(id)) {
            // ⚠️ 用 QKeySequenceEdit 而**不是**「把快捷键当文本填进单元格」。
            //    后者要求用户自己拼 "Ctrl+Alt+Shift+F9" 这种字符串 ——
            //    拼错一个词就静默失效；而且它把「改单元格文本」当成编辑
            //    信号，程序性改动（改颜色、改提示）会触发同一条路径，
            //    一不小心就成环 —— 这个坑踩过一次，点「设置」直接闪退。
            //    QKeySequenceEdit 让用户**直接按键**，也把编辑和渲染分开。
            auto* editor = new QKeySequenceEdit(manager->current(id), tableShortcuts_);
            editor->setClearButtonEnabled(true);
            connect(editor, &QKeySequenceEdit::keySequenceChanged, this,
                    [this, id](const QKeySequence& sequence) {
                        if (updatingShortcuts_) return;
                        if (mw_ == nullptr || mw_->shortcuts() == nullptr) return;
                        mw_->shortcuts()->setSequence(id, sequence);
                        mw_->shortcuts()->save();
                        // 冲突提示要跟着刷新；本函数全程挡信号，不会回环。
                        refreshShortcutConflicts();
                    });
            tableShortcuts_->setCellWidget(row, 1, editor);
            continue;
        }

        // 保留键：只读文本，不给录制控件。
        auto* locked = new QTableWidgetItem(
            QStringLiteral("%1（保留，不可更改）")
                .arg(manager->current(id).toString(QKeySequence::NativeText)));
        locked->setFlags(locked->flags() & ~Qt::ItemIsEditable);
        locked->setForeground(dr::Theme::disabled());
        locked->setToolTip(QStringLiteral("Esc / 空格 / 方向键等是系统的退路，不允许改动"));
        tableShortcuts_->setItem(row, 1, locked);
    }

    refreshShortcutConflicts();
    // 行内容变了（控件宽度也随之变）→ 重新按内容 + 填满分配列宽。
    fitColumnsToContent(tableShortcuts_, 60);
}

void SettingsPage::onResetShortcuts() {
    if (mw_ == nullptr || mw_->shortcuts() == nullptr) return;
    const auto answer = QMessageBox::question(
        this, QStringLiteral("恢复默认快捷键"),
        QStringLiteral("将把全部快捷键恢复为出厂设置。\n确定继续？"),
        QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
    if (answer != QMessageBox::Yes) return;

    mw_->shortcuts()->resetToDefaults();
    mw_->shortcuts()->save();
    reloadShortcuts();
}

int SettingsPage::refreshShortcutConflicts() {
    if (labelShortcutStatus_ == nullptr || tableShortcuts_ == nullptr || mw_ == nullptr ||
        mw_->shortcuts() == nullptr) {
        return 0;
    }
    // ⚠️ 本函数只做**程序性**的样式改写，不是用户编辑。必须挡信号 ——
    //    曾经因为不挡而「改样式 → 触发自己的槽 → 又改样式」无限递归，
    //    栈溢出，点一下「设置」就闪退。
    const QSignalBlocker blocker(tableShortcuts_);

    ShortcutManager* manager = mw_->shortcuts();
    const QHash<QString, QStringList> conflicts = manager->conflicts();

    const QString normalStyle;
    const QString conflictStyle =
        QStringLiteral("QKeySequenceEdit { background-color: %1; }")
            .arg(dr::Theme::accentHover().name());

    for (int row = 0; row < tableShortcuts_->rowCount(); ++row) {
        QTableWidgetItem* nameItem = tableShortcuts_->item(row, 0);
        if (nameItem == nullptr) continue;
        const QString id = nameItem->data(Qt::UserRole).toString();
        const bool conflicted = conflicts.contains(id);

        nameItem->setBackground(conflicted ? QBrush(dr::Theme::accentHover()) : QBrush());
        if (auto* editor = qobject_cast<QKeySequenceEdit*>(
                tableShortcuts_->cellWidget(row, 1))) {
            editor->setStyleSheet(conflicted ? conflictStyle : normalStyle);
            editor->setToolTip(
                conflicted
                    ? QStringLiteral("与「%1」冲突 —— 该键只会触发其中一个").arg(
                          conflicts.value(id).join(QStringLiteral("」「")))
                    : QString());
        }
    }

    if (conflicts.isEmpty()) {
        labelShortcutStatus_->setText(QStringLiteral("没有冲突。"));
        labelShortcutStatus_->setStyleSheet(QString());
    } else {
        // ⚠️ 按**冲突组**去重，不是按 id。A 与 B 相撞时两边都会出现在
        //    conflicts 里，按 id 去重会把同一组报两遍
        //    （「A 与 B」+「B 与 A」），用户以为有两处冲突。
        QSet<QString> reportedGroups;
        QStringList lines;
        for (auto it = conflicts.constBegin(); it != conflicts.constEnd(); ++it) {
            QStringList members{manager->displayName(it.key())};
            members << it.value();
            members.sort();
            const QString key = members.join(QLatin1Char('\u0001'));
            if (reportedGroups.contains(key)) continue;
            reportedGroups.insert(key);
            lines << QStringLiteral("「%1」").arg(members.join(QStringLiteral("」「")));
        }
        labelShortcutStatus_->setText(
            QStringLiteral("有 %1 组快捷键冲突，冲突的按键只会触发其中一个：\n%2")
                .arg(lines.size())
                .arg(lines.join(QStringLiteral("\n"))));
        labelShortcutStatus_->setStyleSheet(
            QStringLiteral("color: %1;").arg(dr::Theme::accentHover().name()));
    }
    return conflicts.size();
}

void SettingsPage::reloadDataStats() {
    const qint64 images = db_->scalar(QStringLiteral("SELECT COUNT(*) FROM image_record"),
                                      {}, 0)
                             .toLongLong();
    const qint64 defects = db_->scalar(QStringLiteral("SELECT COUNT(*) FROM defect_result"), {}, 0)
                              .toLongLong();
    const qint64 active = db_->scalar(QStringLiteral("SELECT COUNT(*) FROM defect_result "
                                                      "WHERE status = 'ACTIVE'"),
                                      {}, 0)
                              .toLongLong();
    const qint64 changes = db_->scalar(QStringLiteral("SELECT COUNT(*) FROM defect_change_log"),
                                       {}, 0)
                               .toLongLong();

    labelStats_->setText(QStringLiteral("数据目录：%1\n"
                                        "影像：%2 条\n缺陷：%3 条（有效 %4 条）\n"
                                        "复核变更：%5 条\n"
                                        "原图占用：%6\n展示图占用：%7")
                             .arg(mw_->paths().dataDir)
                             .arg(images)
                             .arg(defects)
                             .arg(active)
                             .arg(changes)
                             .arg(formatBytes(directorySize(mw_->paths().imagesDir())),
                                  formatBytes(directorySize(mw_->paths().previewsDir()))));
}

void SettingsPage::onOpenDataDir() {
    QDir().mkpath(mw_->paths().dataDir);
    if (!QDesktopServices::openUrl(QUrl::fromLocalFile(mw_->paths().dataDir))) {
        QMessageBox::information(this, QStringLiteral("数据目录"),
                                 mw_->paths().dataDir);
    }
}

void SettingsPage::onChangeDataDir() {
    if (mw_ == nullptr) return;

    const QString current = QDir(mw_->paths().dataDir).absolutePath();
    const QString chosen = QFileDialog::getExistingDirectory(
        this, QStringLiteral("选择新的数据目录"), QDir::homePath(),
        QFileDialog::ShowDirsOnly | QFileDialog::DontResolveSymlinks);
    if (chosen.isEmpty()) return;
    const QString target = QDir(chosen).absolutePath();

    if (target == current) {
        QMessageBox::information(this, QStringLiteral("未更改"),
                                 QStringLiteral("选择的目录与当前数据目录相同。"));
        return;
    }
    if (target.startsWith(current + QLatin1Char('/')) ||
        current.startsWith(target + QLatin1Char('/'))) {
        QMessageBox::warning(this, QStringLiteral("目录非法"),
                             QStringLiteral("新旧数据目录不能互相包含，请换一个。"));
        return;
    }

    // 目标必须为空 —— 搬迁是「移动」语义，不覆盖已有内容。
    const QDir targetDir(target);
    if (!targetDir.exists() && !QDir().mkpath(target)) {
        QMessageBox::warning(this, QStringLiteral("目录不可用"),
                             QStringLiteral("无法创建目录：%1").arg(target));
        return;
    }
    if (!targetDir
             .entryInfoList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden |
                            QDir::System)
             .isEmpty()) {
        QMessageBox::warning(
            this, QStringLiteral("目标目录非空"),
            QStringLiteral("请选择一个**空目录**（或先清空它）：\n%1").arg(target));
        return;
    }

    if (QMessageBox::question(
            this, QStringLiteral("更改数据目录"),
            QStringLiteral("将把现有数据从\n%1\n移动到\n%2\n\n"
                           "移动后需要**重启程序**。数据库中的记录不受影响。\n\n"
                           "是否继续？")
                .arg(current, target)) != QMessageBox::Yes) {
        return;
    }

    // ⚠️ 先把 WAL 落盘：否则「只搬 .db、不搬 -wal」会丢最近的写入。
    if (db_ != nullptr) db_->execute(QStringLiteral("PRAGMA wal_checkpoint(TRUNCATE);"));

    const QString error = AppPaths::moveDataDirectory(current, target);
    if (!error.isEmpty()) {
        QMessageBox::critical(this, QStringLiteral("移动失败"), error);
        return;
    }
    AppPaths::setConfiguredDataDir(target);

    Logger::instance().app(QStringLiteral("INFO"), QLatin1String(kLogger),
                           QStringLiteral("数据目录改为 %1（原 %2）").arg(target, current));
    QMessageBox::information(
        this, QStringLiteral("更改数据目录"),
        QStringLiteral("数据已移动到：\n%1\n\n请重启程序，新的数据目录才会生效。")
            .arg(target));
    // ⚠️ 本进程的 paths 仍指向旧目录（内容已搬空），别在这里重新统计 ——
    //    那会显示「旧目录 + 0 占用」，反而误导。直接说明待重启生效。
    if (labelStats_ != nullptr) {
        labelStats_->setText(QStringLiteral("数据目录已更改为：%1\n（重启程序后生效）")
                                 .arg(target));
    }
}

}  // namespace weld