#include "ui/pages/detection_page.h"

#include <QAbstractItemView>
#include <QBrush>
#include <QCheckBox>
#include <QColor>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDirIterator>
#include <QDoubleSpinBox>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QImageReader>
#include <QLabel>
#include <QListWidget>
#include <QMessageBox>
#include <QProgressBar>
#include <QPushButton>
#include <QSplitter>
#include <QTableWidget>
#include <QTableWidgetItem>
#include <QVBoxLayout>

#include "app/config.h"
#include "app/logging.h"
#include "core/decode.h"
#include "core/labelme_json.h"
#include "db/repository.h"
#include "ui/infer_palette.h"
#include "ui/main_window.h"
#include "ui/table_utils.h"

namespace weld {
namespace {

/// 与 Python 版 `logs.get_logger(__name__)` 对应。
constexpr const char* kLogger = "weldinspector.ui.pages.detection_page";

/// 「排队中 / 检测中」只是界面上的中间态，不落库（见 detection_page.h）。
constexpr const char* kStatusQueued = "queued";

/// 表里没有的状态用它兜底（显示原始串，便于一眼看出脏数据）。
const QString& fallbackStatusLabel() {
    static const QString value = QStringLiteral("未知状态");
    return value;
}

// -- 三态取值辅助 ------------------------------------------------------------
//
// ⚠️ SQL NULL 落成 **invalid QVariant**（见 db/database.h 的说明）。所以
// 「读」这一侧一律判 isValid()，NULL 走 nullopt —— 绝不能拿 0 顶替，
// 否则「未定级」会被显示成「0 级 / 合格」。
std::optional<double> optDouble(const QVariantMap& row, const QString& key) {
    const QVariant value = row.value(key);
    if (!value.isValid() || value.isNull()) return std::nullopt;
    return value.toDouble();
}

std::optional<int> optInt(const QVariantMap& row, const QString& key) {
    const QVariant value = row.value(key);
    if (!value.isValid() || value.isNull()) return std::nullopt;
    return value.toInt();
}

std::optional<qint64> optId(const QVariantMap& row, const QString& key) {
    const QVariant value = row.value(key);
    if (!value.isValid() || value.isNull()) return std::nullopt;
    return value.toLongLong();
}

}  // namespace

QHash<QString, StatusStyle> detectStatusStyles() {
    // 与 Python 的 _STATUS_STYLE 逐条对应。
    static const QHash<QString, StatusStyle> styles = {
        {QString::fromLatin1(STATUS_PENDING), {QStringLiteral("待检测"), QStringLiteral("#909399")}},
        {QString::fromLatin1(kStatusQueued), {QStringLiteral("排队中"), QStringLiteral("#909399")}},
        {QString::fromLatin1(STATUS_DETECTING), {QStringLiteral("检测中"), QStringLiteral("#e6a23c")}},
        {QString::fromLatin1(STATUS_COMPLETED), {QStringLiteral("已完成"), QStringLiteral("#67c23a")}},
        {QString::fromLatin1(STATUS_FAILED), {QStringLiteral("失败"), QStringLiteral("#f56c6c")}},
        {QString::fromLatin1(STATUS_REVIEWED), {QStringLiteral("已复核"), QStringLiteral("#409eff")}},
    };
    return styles;
}

// ===========================================================================
// ImportDialog
// ===========================================================================

ImportDialog::ImportDialog(const QVector<QVariantMap>& models,
                           const QVector<QVariantMap>& standards,
                           const QVector<QVariantMap>& settings, double defaultConf,
                           const QString& defaultImageType, const QString& defaultSourceType,
                           const QString& defaultStandardNo, qint64 defaultSettingsId,
                           QWidget* parent)
    : QDialog(parent) {
    // models 只在这里占位：Python 版把模型列表传进来但从没用过（模型是
    // 自动登记的，见 MainWindow::adoptModel）。保留形参是为了和 Python
    // 签名一一对应，将来真要「按模型导入」时不用再改调用方。
    Q_UNUSED(models);

    setWindowTitle(QStringLiteral("导入图片"));
    resize(560, 460);

    auto* layout = new QVBoxLayout(this);

    auto* title = new QLabel(QStringLiteral("<b>选择要检测的图片</b>"), this);
    layout->addWidget(title);

    listFiles_ = new QListWidget(this);
    listFiles_->setMinimumHeight(150);
    listFiles_->setSelectionMode(QAbstractItemView::SelectionMode::ExtendedSelection);
    layout->addWidget(listFiles_);

    auto* row = new QHBoxLayout();
    btnAddFiles_ = new QPushButton(QStringLiteral("添加文件"), this);
    btnAddDir_ = new QPushButton(QStringLiteral("添加目录"), this);
    btnRemove_ = new QPushButton(QStringLiteral("移除选中"), this);
    row->addWidget(btnAddFiles_);
    row->addWidget(btnAddDir_);
    row->addWidget(btnRemove_);
    row->addStretch(1);
    layout->addLayout(row);
    connect(btnAddFiles_, &QPushButton::clicked, this, &ImportDialog::addFiles);
    connect(btnAddDir_, &QPushButton::clicked, this, &ImportDialog::addDirectory);
    connect(btnRemove_, &QPushButton::clicked, this, &ImportDialog::removeSelected);

    auto* hint = new QLabel(QStringLiteral("支持 jpg/png/webp/tif/bmp/dcm；DICOM 需 GDCM"),
                            this);
    hint->setStyleSheet(QStringLiteral("color:#909399;"));
    layout->addWidget(hint);

    auto* form = new QFormLayout();

    // 可编辑：来源类型的取值来自别的系统，固定下拉框会让用户没法填。
    cmbSource_ = new QComboBox(this);
    cmbSource_->setEditable(true);
    cmbSource_->addItems(sourceTypes());
    cmbSource_->setCurrentText(defaultSourceType);
    form->addRow(QStringLiteral("来源类型"), cmbSource_);

    cmbImageType_ = new QComboBox(this);
    cmbImageType_->addItems(imageTypes());
    if (imageTypes().contains(defaultImageType)) cmbImageType_->setCurrentText(defaultImageType);
    form->addRow(QStringLiteral("影像类型"), cmbImageType_);

    spinConf_ = new QDoubleSpinBox(this);
    spinConf_->setRange(0.01, 1.0);
    spinConf_->setSingleStep(0.05);
    spinConf_->setDecimals(2);
    spinConf_->setValue(defaultConf);
    form->addRow(QStringLiteral("置信度阈值"), spinConf_);

    cmbStandard_ = new QComboBox(this);
    cmbStandard_->addItem(QStringLiteral("（不指定）"), QString());
    for (const QVariantMap& standard : standards) {
        cmbStandard_->addItem(QStringLiteral("%1 %2")
                                  .arg(standard.value(QStringLiteral("standard_no")).toString(),
                                       standard.value(QStringLiteral("standard_name")).toString()),
                              standard.value(QStringLiteral("standard_no")));
    }
    if (!defaultStandardNo.isEmpty()) {
        const int index = cmbStandard_->findData(defaultStandardNo);
        if (index >= 0) cmbStandard_->setCurrentIndex(index);
    }
    form->addRow(QStringLiteral("行业标准"), cmbStandard_);

    cmbSettings_ = new QComboBox(this);
    cmbSettings_->addItem(QStringLiteral("（不指定）"), QVariant());
    for (const QVariantMap& setting : settings) {
        const QString label = QStringLiteral("%1 - %2 - %3")
                                  .arg(setting.value(QStringLiteral("evaluation_level")).toString().isEmpty()
                                           ? QStringLiteral("-")
                                           : setting.value(QStringLiteral("evaluation_level")).toString(),
                                       setting.value(QStringLiteral("exposure_method")).toString().isEmpty()
                                           ? QStringLiteral("-")
                                           : setting.value(QStringLiteral("exposure_method")).toString(),
                                       setting.value(QStringLiteral("workpiece_type")).toString().isEmpty()
                                           ? QStringLiteral("-")
                                           : setting.value(QStringLiteral("workpiece_type")).toString());
        cmbSettings_->addItem(label, setting.value(QStringLiteral("id")));
    }
    if (defaultSettingsId > 0) {
        const int index = cmbSettings_->findData(QVariant::fromValue<qint64>(defaultSettingsId));
        if (index >= 0) cmbSettings_->setCurrentIndex(index);
    }
    form->addRow(QStringLiteral("评定配置"), cmbSettings_);

    // ⚠️ 这个勾选框在 Python 版里建了但**从来没被读过** —— 导入永远走
    //    「追加到已有列表」（_import 只 append，不清空）。这里保持一致，
    //    但要说清楚：它目前是装饰。真要让它生效，得先想清楚「勾选时替换、
    //    不勾选时追加」的交互与「用户已检测了一半的队列」怎么相处。
    chkKeep_ = new QCheckBox(QStringLiteral("导入后不清空已导入列表"), this);
    chkKeep_->setChecked(true);
    chkKeep_->setToolTip(QStringLiteral("导入始终是追加到当前列表，不清空已有条目。"));
    form->addRow(QString(), chkKeep_);
    layout->addLayout(form);

    auto* buttons = new QDialogButtonBox(
        QDialogButtonBox::StandardButton::Ok | QDialogButtonBox::StandardButton::Cancel, this);
    connect(buttons, &QDialogButtonBox::accepted, this, &ImportDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &ImportDialog::reject);
    layout->addWidget(buttons);
}

void ImportDialog::addFiles() {
    // 筛选串用 imageSuffixes() 而不是手写：core/decode.h 是唯一的真源。
    QStringList patterns;
    for (const QString& suffix : imageSuffixes()) patterns << QStringLiteral("*%1").arg(suffix);
    const QString filter =
        QStringLiteral("图片 (%1);;所有文件 (*)").arg(patterns.join(QLatin1Char(' ')));
    const QStringList paths = QFileDialog::getOpenFileNames(
        this, QStringLiteral("选择图片"), QString(), filter);
    appendPaths(paths);
}

void ImportDialog::addDirectory() {
    const QString directory = QFileDialog::getExistingDirectory(this, QStringLiteral("选择目录"));
    if (directory.isEmpty()) return;

    // 递归扫，按后缀筛。后缀比较统一转小写 —— 「IMG_001.DCM」在 Windows 上
    // 很常见，Python 那边也是 p.suffix.lower()。
    const QStringList suffixes = imageSuffixes();
    QStringList found;
    QDirIterator it(directory, QDir::Files | QDir::NoDotAndDotDot,
                        QDirIterator::Subdirectories);
    while (it.hasNext()) {
        const QString path = it.next();
        if (suffixes.contains(QStringLiteral(".") + QFileInfo(path).suffix().toLower()))
            found << path;
    }
    // 排序：QDirIterator 的顺序是文件系统给的，不同机器不一样。用户按目录
    // 批量导入时期待的是可预期的顺序（否则检测日志的顺序每次都变）。
    found.sort();
    appendPaths(found);
}

void ImportDialog::appendPaths(const QStringList& paths) {
    // 去重：同一个文件既被「添加文件」选到又被目录扫到时不该出现两次
    // （重复导入会让同一张图落两条 image_record）。
    for (const QString& path : paths) {
        if (m_files.contains(path)) continue;
        m_files << path;
    }
    refreshFiles();
}

void ImportDialog::removeSelected() {
    // 倒序删：正序删会让后面待删的下标错位，选 3 行可能只删掉 2 行。
    QList<int> rows;
    for (QListWidgetItem* item : listFiles_->selectedItems()) rows << listFiles_->row(item);
    std::sort(rows.begin(), rows.end(), std::greater<int>());
    for (int row : rows) {
        if (row >= 0 && row < m_files.size()) m_files.removeAt(row);
    }
    refreshFiles();
}

void ImportDialog::refreshFiles() {
    listFiles_->clear();
    for (const QString& path : m_files) {
        const QFileInfo info(path);
        const double sizeKb = info.exists() ? double(info.size()) / 1024.0 : 0.0;
        listFiles_->addItem(QStringLiteral("%1　(%2 KB)")
                                .arg(info.fileName())
                                .arg(sizeKb, 0, 'f', 0));
    }
}

ImportParams ImportDialog::params() const {
    ImportParams params;
    // 来源类型可为空串（用户手输后删掉了）—— 回落默认，别写个空值进库。
    params.sourceType = cmbSource_->currentText().trimmed();
    if (params.sourceType.isEmpty()) params.sourceType = SOURCE_TYPE_DEFAULT;
    params.imageType = cmbImageType_->currentText();
    params.conf = spinConf_->value();
    params.standardNo = cmbStandard_->currentData().toString();
    const QVariant settingsId = cmbSettings_->currentData();
    if (settingsId.isValid() && !settingsId.isNull())
        params.settingsId = settingsId.toLongLong();
    return params;
}

// ===========================================================================
// DetectionPage
// ===========================================================================

DetectionPage::DetectionPage(MainWindow* owner, QWidget* parent)
    : QWidget(parent), mw_(owner) {
    Q_ASSERT(mw_ != nullptr);
    buildUi();
    reloadSettingsIntoForm();
    setModelReady(false, QStringLiteral("未配置模型"));
}

DetectionPage::~DetectionPage() {
    // ⚠️ 析构时若推理线程还在跑，QThread 成员被析构会打印
    //    "QThread: Destroyed while thread is still running" 并直接 abort ——
    //    用户在检测过程中关掉程序就会踩到。
    //
    //    做法：先 cancel（只是不再接下一张，当前那张跑完），再 quit 让事件
    //    循环退出，最后 wait。ONNX 的一次 Run 不可打断，所以这里最多等
    //    一张图的时间；换成 terminate 只会让 detect.log 少一条记录。
    if (thread_ != nullptr && thread_->isRunning()) {
        if (worker_ != nullptr) worker_->cancel();
        thread_->quit();
        thread_->wait();
    }
}

void DetectionPage::buildUi() {
    auto* root = new QVBoxLayout(this);

    // -- 顶部工具条 --------------------------------------------------------
    auto* bar = new QHBoxLayout();
    btnImport_ = new QPushButton(QStringLiteral("导入图片"), this);
    btnClear_ = new QPushButton(QStringLiteral("清空"), this);
    btnDetect_ = new QPushButton(QStringLiteral("开始智能评定"), this);
    btnDetect_->setObjectName(QStringLiteral("primaryButton"));
    btnCancel_ = new QPushButton(QStringLiteral("取消"), this);
    btnCancel_->setEnabled(false);
    lblProgress_ = new QLabel(QString(), this);

    bar->addWidget(btnImport_);
    bar->addWidget(btnClear_);
    bar->addStretch(1);
    bar->addWidget(btnDetect_);
    bar->addWidget(btnCancel_);
    bar->addWidget(lblProgress_);
    root->addLayout(bar);

    connect(btnImport_, &QPushButton::clicked, this, &DetectionPage::openImportDialog);
    connect(btnClear_, &QPushButton::clicked, this, &DetectionPage::clearItems);
    connect(btnDetect_, &QPushButton::clicked, this, &DetectionPage::startDetect);
    connect(btnCancel_, &QPushButton::clicked, this, &DetectionPage::cancelDetect);

    progress_ = new QProgressBar(this);
    progress_->setVisible(false);
    progress_->setTextVisible(true);
    root->addWidget(progress_);

    // -- 三栏 --------------------------------------------------------------
    auto* splitter = new QSplitter(Qt::Orientation::Horizontal, this);

    listImages_ = new QListWidget(this);
    listImages_->setFixedWidth(210);
    splitter->addWidget(listImages_);

    // 本页只看不画：画框是「人工复查」页的活。用户在这里误拖出一个框，
    // 会以为缺陷被改了。
    imageView_ = new ImageView(this);
    imageView_->setDrawEnabled(false);
    splitter->addWidget(imageView_);

    splitter->addWidget(buildDefectPanel());
    splitter->setStretchFactor(1, 1);
    root->addWidget(splitter, 1);

    // -- 底部信息 ----------------------------------------------------------
    lblInfo_ = new QLabel(QStringLiteral("请先导入图片"), this);
    lblInfo_->setStyleSheet(QStringLiteral("color:#606266;padding:4px;"));
    root->addWidget(lblInfo_);

    connect(listImages_, &QListWidget::currentRowChanged, this, &DetectionPage::onSelectImage);
    connect(imageView_, &ImageView::boxSelected, this, &DetectionPage::onBoxSelected);
}

QWidget* DetectionPage::buildDefectPanel() {
    auto* panel = new QWidget(this);
    panel->setFixedWidth(360);
    auto* layout = new QVBoxLayout(panel);
    layout->setContentsMargins(8, 8, 8, 8);

    auto* header = new QHBoxLayout();
    auto* title = new QLabel(QStringLiteral("<b>缺陷列表</b>"), panel);
    lblDefectCount_ = new QLabel(QStringLiteral("0 个"), panel);
    lblDefectCount_->setStyleSheet(QStringLiteral("color:#909399;"));
    header->addWidget(title);
    header->addWidget(lblDefectCount_);
    header->addStretch(1);
    layout->addLayout(header);

    tableDefects_ = new QTableWidget(0, 5, panel);
    tableDefects_->setHorizontalHeaderLabels({QStringLiteral("类别"), QStringLiteral("置信度"),
                                             QStringLiteral("等级"), QStringLiteral("面积(px²)"),
                                             QStringLiteral("来源")});
    // 行号对读缺陷列表没有帮助，还白占一列宽度。
    tableDefects_->verticalHeader()->setVisible(false);
    tableDefects_->setSelectionBehavior(QAbstractItemView::SelectionBehavior::SelectRows);
    tableDefects_->setSelectionMode(QAbstractItemView::SelectionMode::SingleSelection);
    // 缺陷字段是判据结果，不该能在表格里就地改 —— 改要走「人工复查」页，
    // 那里有完整的变更留痕。
    tableDefects_->setEditTriggers(QAbstractItemView::EditTrigger::NoEditTriggers);
    // 横向滚动条一出现就说明列宽算错了：面板固定 360px，5 列按权重分配即可。
    tableDefects_->setHorizontalScrollBarPolicy(Qt::ScrollBarPolicy::ScrollBarAlwaysOff);
    tableDefects_->setVerticalScrollMode(QAbstractItemView::ScrollMode::ScrollPerPixel);
    layout->addWidget(tableDefects_, 1);
    connect(tableDefects_, &QTableWidget::cellClicked, this, &DetectionPage::onDefectCellClicked);

    lblGrade_ = new QLabel(QString(), panel);
    lblGrade_->setWordWrap(true);
    layout->addWidget(lblGrade_);

    auto* btnRow = new QHBoxLayout();
    btnReview_ = new QPushButton(QStringLiteral("人工复查"), panel);
    btnRow->addWidget(btnReview_);
    layout->addLayout(btnRow);

    btnExport_ = new QPushButton(QStringLiteral("导出 labelme JSON"), panel);
    layout->addWidget(btnExport_);

    connect(btnReview_, &QPushButton::clicked, this, &DetectionPage::gotoReview);
    connect(btnExport_, &QPushButton::clicked, this, &DetectionPage::exportCurrent);

    return panel;
}

void DetectionPage::reloadSettingsIntoForm() {
    Database& db = mw_->db();
    defaultConf_ = db.getSetting(QString::fromLatin1(kKeyConfThreshold), 0.25).toDouble();
    defaultImageType_ =
        db.getSetting(QString::fromLatin1(kKeyImageType), QStringLiteral("X-RAY")).toString();
    defaultSourceType_ = db.getSetting(QString::fromLatin1(kKeySourceType),
                                       SOURCE_TYPE_DEFAULT)
                             .toString();
    defaultStandardNo_ = db.getSetting(QString::fromLatin1(kKeyStandardNo), QString()).toString();
    defaultSettingsId_ = db.getSetting(QString::fromLatin1(kKeySettingsId), 0).toLongLong();
}

void DetectionPage::setModelReady(bool ready, const QString& message) {
    modelReady_ = ready;
    updateDetectButton();
    if (!ready) {
        if (!message.isEmpty()) lblInfo_->setText(message);
        imageView_->clear();
    } else if (current_ < 0) {
        // 模型就绪后把「未配置模型」这类占位文案清掉。
        lblInfo_->setText(QStringLiteral("模型已就绪，请导入图片开始检测"));
    }
}

void DetectionPage::setDefaultThreshold(double value) {
    defaultConf_ = value;
}

void DetectionPage::updateDetectButton() {
    // 模型就绪 **且** 队列非空才让点 —— 和 Python 的
    // `ready and bool(items)` 一致。
    btnDetect_->setEnabled(modelReady_ && !items_.isEmpty());
}

// -- 导入 --------------------------------------------------------------------

void DetectionPage::openImportDialog() {
    ImportDialog dialog(mw_->repo().listModels(), mw_->repo().listStandards(),
                        mw_->repo().listSettings(), defaultConf_, defaultImageType_,
                        defaultSourceType_, defaultStandardNo_, defaultSettingsId_, this);
    if (dialog.exec() != QDialog::DialogCode::Accepted) return;
    importFiles(dialog.files(), dialog.params());
}

void DetectionPage::importFiles(const QStringList& files, const ImportParams& params) {
    if (files.isEmpty()) return;

    Repository& repo = mw_->repo();
    const QString operatorName =
        mw_->db().getSetting(QString::fromLatin1(kKeyOperator), QString()).toString();
    const QVariantMap model = repo.activeModel();
    const std::optional<qint64> modelId = optId(model, QStringLiteral("model_id"));
    const QString modelVersion = model.value(QStringLiteral("version")).toString();

    int failed = 0;
    for (const QString& path : files) {
        // ⚠️ 存原图这一步会抛（磁盘满 / 源文件被占用）。一个文件失败不该
        //    整批中断 —— 用户导 200 张时第 137 张失败，前 136 张也得留下。
        try {
            const StoredFile stored = repo.storeOriginal(path);

            // ⚠️ 读不出尺寸**不是致命错误**：原图已入库，让解码阶段去报更准的错。
            //
            // 这里**不用** QImageReader —— 它读不了 DICOM / 多页 TIFF，
            // 会让所有放射底片的 width/height 都落成 NULL（列表上尺寸列全是「-」），
            // 看着像 bug。改用 core/decode 的魔数嗅探：它与推理走同一套判定，
            // 扩展名是错的也没关系（DICOM 常叫 .ima 甚至没后缀）。
            std::optional<int> width;
            std::optional<int> height;
            {
                QFile file(path);
                if (file.open(QIODevice::ReadOnly)) {
                    int dimW = 0;
                    int dimH = 0;
                    if (probeImageSize(file.readAll(), &dimW, &dimH) && dimW > 0 && dimH > 0) {
                        width = dimW;
                        height = dimH;
                    }
                }
            }
            if (!width.has_value() || !height.has_value()) ++failed;

            NewImage image;
            image.fileName = QFileInfo(path).fileName();
            image.filePath = stored.relativePath;
            image.fileSize = static_cast<int>(stored.size);
            image.width = width;
            image.height = height;
            image.imageType = params.imageType;
            image.sourceType = params.sourceType;
            image.modelId = modelId;
            image.modelVersion = modelVersion;
            image.confThreshold = params.conf;
            image.standardNo = params.standardNo;
            image.settingsId = params.settingsId;
            image.operatorName = operatorName;

            const qint64 imageId = repo.createImage(image);

            QueueItem item;
            item.imageId = imageId;
            item.path = path;
            item.fileName = image.fileName;
            item.status = QString::fromLatin1(STATUS_PENDING);
            items_.append(item);
        } catch (const std::exception& error) {
            ++failed;
            Logger::instance().app(
                QStringLiteral("ERROR"), QString::fromLatin1(kLogger),
                QStringLiteral("导入失败 文件=%1 原因=%2")
                    .arg(path, QString::fromUtf8(error.what())));
        }
    }

    refreshList();
    updateDetectButton();
    Logger::instance().app(
        QStringLiteral("INFO"), QString::fromLatin1(kLogger),
        QStringLiteral("导入图片 张数=%1 读不出尺寸=%2 来源=%3 影像类型=%4 操作人=%5")
            .arg(files.size())
            .arg(failed)
            .arg(params.sourceType, params.imageType,
                 operatorName.isEmpty() ? QStringLiteral("-") : operatorName));
}

void DetectionPage::clearItems() {
    if (thread_ != nullptr && thread_->isRunning()) {
        QMessageBox::warning(this, QStringLiteral("正在检测"),
                             QStringLiteral("请先等待当前检测完成或取消。"));
        return;
    }
    items_.clear();
    current_ = -1;
    refreshList();
    imageView_->clear();
    lblInfo_->setText(QStringLiteral("请先导入图片"));
    updateDetectButton();
}

void DetectionPage::refreshList() {
    const QHash<QString, StatusStyle> styles = detectStatusStyles();

    listImages_->blockSignals(true);
    listImages_->clear();
    for (int index = 0; index < items_.size(); ++index) {
        const QueueItem& item = items_.at(index);
        const auto it = styles.constFind(item.status);
        // 兜底时显示原始状态串（与 Python 的 `_STATUS_STYLE.get(status,
        // (status, "#909399"))` 一致）：未知状态本身就是要看的信息，
        // 替换成「未知」就把它藏起来了。
        const QString label =
            it != styles.constEnd() ? it->label
                                    : (item.status.isEmpty() ? fallbackStatusLabel() : item.status);
        const QString color = it != styles.constEnd() ? it->color : QStringLiteral("#909399");

        // 两行文字：序号+文件名 / 状态。纯文字列表不分组的话，20 张以后
        // 分不清哪张是哪张。
        auto* entry = new QListWidgetItem(
            QStringLiteral("%1. %2\n%3").arg(index + 1).arg(item.fileName, label), listImages_);
        entry->setForeground(QBrush(QColor(color)));
        entry->setToolTip(item.error.isEmpty() ? item.fileName : item.error);
    }
    listImages_->blockSignals(false);

    if (!items_.isEmpty() && listImages_->currentRow() < 0) {
        listImages_->setCurrentRow(0);
    } else if (items_.isEmpty()) {
        current_ = -1;
        clearDefectTable();
    }
}

// -- 推理 --------------------------------------------------------------------

void DetectionPage::startDetect() {
    if (thread_ != nullptr && thread_->isRunning()) return;
    // 上一批的线程已退出、但 finished 还没送到 GUI 线程（排队中）时，这里
    // 是唯一的回收点：不等它就把 thread_ 覆盖掉，旧线程对象会泄漏。
    // onThreadFinished 的 sender() 检查保证不会误伤即将创建的新批次。
    if (thread_ != nullptr) onThreadFinished();
    if (!mw_->isModelReady()) {
        QMessageBox::warning(this, QStringLiteral("无模型"),
                             QStringLiteral("请先到「设置」页配置并加载 ONNX 模型。"));
        return;
    }

    // 只跑 pending / failed —— completed 的重跑入口在「历史任务」页，
    // 这里再跑一遍会把用户刚复核完的结果覆盖掉。
    QVector<int> pending;
    for (int i = 0; i < items_.size(); ++i) {
        const QString& status = items_.at(i).status;
        if (status == QLatin1String(STATUS_PENDING) || status == QLatin1String(STATUS_FAILED))
            pending.append(i);
    }
    if (pending.isEmpty()) {
        QMessageBox::information(this, QStringLiteral("提示"),
                                 QStringLiteral("没有待检测的图片，请先导入。"));
        return;
    }

    QVector<DetectJob> jobs;
    jobs.reserve(pending.size());
    for (int index : pending) {
        QueueItem& item = items_[index];
        item.status = QString::fromLatin1(kStatusQueued);
        item.error.clear();

        DetectJob job;
        job.imageId = item.imageId;
        job.path = item.path;
        job.fileName = item.fileName;
        job.status = item.status;
        jobs.append(job);
    }
    refreshList();

    // ⚠️ worker 只持有 detector / preprocess 的**指针**，不拥有它们。
    //    detector 归 MainWindow（窗口活着就一直有效），preprocess 是本页
    //    成员（比 worker 活得久）。
    // ⚠️ Repository::classNameMap() 返回 QMap<QString,qint64>，而
    //    DetectWorker 要 QHash<QString,int>（qint64 在 64 位下就是 long long，
    //    但 QMap/QHash 的模板参数不同，必须逐项转换，不能直接隐式转容器）。
    QHash<QString, int> classIdMap;
    const QMap<QString, qint64> names = mw_->repo().classNameMap();
    for (auto it = names.cbegin(); it != names.cend(); ++it)
        classIdMap.insert(it.key(), int(it.value()));

    worker_ = new DetectWorker(mw_->detector(), &preprocess_, jobs, defaultConf_,
                               classIdMap);

    thread_ = new QThread(this);
    worker_->moveToThread(thread_);
    connect(thread_, &QThread::started, worker_, &DetectWorker::run);

    // ★ 跨线程连接：worker 住在线程对象里，接收者是 GUI 线程的 QObject
    //   ⇒ Qt 自动选 QueuedConnection，槽函数在 GUI 线程执行。这正是我们要
    //   的：QImage / QWidget 都只碰 GUI 线程那一侧。
    connect(worker_, &DetectWorker::itemStarted, this, &DetectionPage::onItemStarted);
    connect(worker_, &DetectWorker::itemDone, this, &DetectionPage::onItemDone);
    connect(worker_, &DetectWorker::itemFailed, this, &DetectionPage::onItemFailed);
    connect(worker_, &DetectWorker::allDone, this, &DetectionPage::onAllDone);
    connect(worker_, &DetectWorker::fatal, this, &DetectionPage::onFatal);

    // allDone 之后线程的事件循环要退出，否则 quit() 不会被处理，
    // QThread 会一直 isRunning()，下一批就再也起不来。
    //
    // ⚠️ **必须 DirectConnection**：QThread 对象本身住在 GUI 线程，用默认的
    //    AutoConnection 会把 quit() 排进 GUI 事件队列；而 onAllDone 就在
    //    GUI 线程里，二者谁先谁后不确定。一旦 onAllDone 先跑并在里面
    //    wait()，而排队的 quit() 迟迟等不到 GUI 事件循环 → 死锁。
    //    QThread::quit() 本身是线程安全的，直接在工作线程里调用最稳。
    connect(worker_, &DetectWorker::allDone, thread_, &QThread::quit, Qt::DirectConnection);
    // worker 在线程结束时删除。⚠️ 必须在 **finished** 之后 deleteLater：
    //   allDone 里 delete 的话 worker 还正在发信号，等于在信号处理中途
    //   销毁发送者。
    connect(thread_, &QThread::finished, worker_, &QObject::deleteLater);
    // 线程对象本身也得回收：它是本页的子对象，不 delete 就会一批一批地
    // 泄漏；而且本页析构时若还有线程在跑，QThread 会直接 abort
    // （"QThread: Destroyed while thread is still running"）。
    // 在 finished 里做，而不是在 onAllDone 里 wait()：这里不用阻塞 GUI 线程。
    connect(thread_, &QThread::finished, this, &DetectionPage::onThreadFinished);

    progress_->setVisible(true);
    progress_->setRange(0, pending.size());
    progress_->setValue(0);
    btnDetect_->setEnabled(false);
    btnCancel_->setEnabled(true);
    batchStarted_ = nowMs();
    batchCanceled_ = false;

    Logger::instance().logBatchStart(pending.size(), defaultConf_, modelLabel(), deviceName());
    thread_->start();
}

QString DetectionPage::modelLabel() const {
    const QVariantMap model = mw_->repo().activeModel();
    if (model.isEmpty()) return QString();
    QString name = model.value(QStringLiteral("model_name")).toString().trimmed();
    const QString version = model.value(QStringLiteral("version")).toString().trimmed();
    if (name.isEmpty() && version.isEmpty()) return QString();
    return version.isEmpty() ? name : QStringLiteral("%1@%2").arg(name, version);
}

QString DetectionPage::deviceName() const {
    if (mw_->detector() == nullptr) return QString();
    // providers() 已是逗号分隔的串（见 core/infer.h），不要重复 join。
    return mw_->detector()->providers();
}

void DetectionPage::cancelDetect() {
    if (worker_ == nullptr) return;
    // ⚠️ cancel 只置标志，不中断：ONNX 的一次 Run 不可打断，强行 terminate
    //    会让 detect.log 少一条记录 —— 比多等几百毫秒更难查。
    batchCanceled_ = true;
    worker_->cancel();
    Logger::instance().app(QStringLiteral("INFO"), QString::fromLatin1(kLogger),
                           QStringLiteral("用户取消检测"));
}

void DetectionPage::onItemStarted(int index, int total, const QString& fileName) {
    if (index < 0 || index >= items_.size()) return;
    items_[index].status = QString::fromLatin1(STATUS_DETECTING);
    lblProgress_->setText(QStringLiteral("检测中 %1/%2：%3").arg(index + 1).arg(total).arg(fileName));
    refreshList();
}

void DetectionPage::onItemDone(int index, qint64 imageId, QVector<Detection> detections,
                               QImage decodedImage, QString fileType, QVariantMap metadata,
                               double elapsedMs) {
    if (index < 0 || index >= items_.size()) return;
    QueueItem& item = items_[index];
    item.status = QString::fromLatin1(STATUS_COMPLETED);

    Repository& repo = mw_->repo();
    // ⚠️ decodedImage 是**工作线程**解出来的图，但现在已经通过 queued
    //    投递到 GUI 线程，本函数全程只在 GUI 线程用它 —— 不存在跨线程
    //    读写同一块像素的竞争。
    const int width = decodedImage.width();
    const int height = decodedImage.height();

    try {
        // 存展示图（DICOM/TIFF 尤其需要，原始文件浏览器打不开）。
        const QString previewRel = repo.storePreview(imageId, decodedImage);

        QVariantMap fields;
        fields.insert(QStringLiteral("preview_path"), previewRel);
        fields.insert(QStringLiteral("file_format"), fileType);
        fields.insert(QStringLiteral("width"), width);
        fields.insert(QStringLiteral("height"), height);
        // resolution 用「宽×高」而不是 DPI：这里记的是像素数，写成
        // "72 dpi" 会和「影像分辨率」这个概念混淆。
        fields.insert(QStringLiteral("resolution"),
                      QStringLiteral("%1×%2").arg(width).arg(height));
        fields.insert(QStringLiteral("detect_status"), QString::fromLatin1(STATUS_COMPLETED));
        fields.insert(QStringLiteral("metadata"), metadata);
        repo.updateImage(imageId, fields);

        // 推理耗时取第一个检测上的值：一张图一次 Run，detections 里每个都
        // 带着同一个 inferenceMs。没有检出时用 0 —— 记 0 比记耗时更诚实
        // （确实没量到），别拿 total_ms 冒充。
        const double inferenceMs = detections.isEmpty() ? 0.0 : detections.first().inferenceMs;
        const QVariantMap model = repo.activeModel();
        repo.replaceAiDefects(imageId, detections, optId(model, QStringLiteral("model_id")),
                              model.value(QStringLiteral("version")).toString(), defaultConf_,
                              inferenceMs);
        repo.refreshDefectCount(imageId);

        // 缓存解码结果：接下来选中这张图时不用再从磁盘读 JPEG。
        previewCache_.insert(imageId, decodedImage);
    } catch (const std::exception& error) {
        item.status = QString::fromLatin1(STATUS_FAILED);
        item.error = QString::fromUtf8(error.what());
        Logger::instance().app(
            QStringLiteral("ERROR"), QString::fromLatin1(kLogger),
            QStringLiteral("写入检测结果失败 image_id=%1 原因=%2")
                .arg(imageId)
                .arg(QString::fromUtf8(error.what())));
    }

    progress_->setValue(index + 1);
    refreshList();
    // 当前正看着这张图就立刻刷新框与缺陷表 —— 否则用户得手动点一下列表
    // 才能看到刚检出的框。
    if (current_ >= 0 && items_.at(current_).imageId == imageId) loadCurrentImage();

    logDetection(imageId, item.fileName, QStringLiteral("OK"), fileType, width, height,
                 detections.isEmpty() ? 0.0 : detections.first().inferenceMs, elapsedMs,
                 detections, QString());
}

void DetectionPage::onItemFailed(int index, const QString& fileName, const QString& reason,
                                 double elapsedMs) {
    if (index < 0 || index >= items_.size()) return;
    QueueItem& item = items_[index];
    item.status = QString::fromLatin1(STATUS_FAILED);
    item.error = reason;

    // 失败也要落库：状态是「这批图处理完了」的一部分，光看界面刷新不出来
    // （关了程序就没了）。
    try {
        QVariantMap fields;
        fields.insert(QStringLiteral("detect_status"), QString::fromLatin1(STATUS_FAILED));
        fields.insert(QStringLiteral("remark"), reason);
        mw_->repo().updateImage(item.imageId, fields);
    } catch (const std::exception& error) {
        Logger::instance().app(
            QStringLiteral("ERROR"), QString::fromLatin1(kLogger),
            QStringLiteral("写入失败状态出错 image_id=%1 原因=%2")
                .arg(item.imageId)
                .arg(QString::fromUtf8(error.what())));
    }

    progress_->setValue(index + 1);
    refreshList();
    logDetection(item.imageId, fileName, QStringLiteral("FAIL"), QString(), 0, 0, 0.0,
                 elapsedMs, QVector<Detection>(), reason);
}

void DetectionPage::onAllDone(int ok, int failed, int defectTotal) {
    progress_->setVisible(false);
    lblProgress_->setText(QStringLiteral("完成：成功 %1 张%2，共检出 %3 个缺陷")
                              .arg(ok)
                              .arg(failed > 0 ? QStringLiteral("，失败 %1 张").arg(failed)
                                              : QString())
                              .arg(defectTotal));
    updateDetectButton();
    btnCancel_->setEnabled(false);

    Logger::instance().logBatchDone(ok, failed, defectTotal, nowMs() - batchStarted_,
                                    batchCanceled_);

    // ⚠️ 这里**不能** delete worker：信号可能还有别的接收者排在后面，
    //   而且 worker 正挂在自己的线程上。删除交给
    //   `thread finished -> worker deleteLater`。
    //   worker_ 指针的清空同理，交给 onThreadFinished —— 在信号真正发完
    //   之前把它置空，会让紧接着的 cancelDetect() 找不到 worker 而静默失败。
}

void DetectionPage::onThreadFinished() {
    // ⚠️ 只处理「当前那一批」的线程：线程退出到 finished 送达 GUI 线程之间
    //   有几毫秒窗口，用户在这段时间里又点了「开始智能评定」是可能的。那样
    //   thread_ 已经指向**新**线程，此时若把旧线程的迟到信号也照单执行，
    //   就会把新线程 deleteLater 掉、worker_ 也置空 —— 下一批必崩。
    //   用 sender() 认领，只有当前批次才动手。
    QThread* sender = qobject_cast<QThread*>(this->sender());
    if (sender != nullptr && sender != thread_) return;

    // 线程已经真的停了（finished 由工作线程末尾发出，经队列回到 GUI 线程）。
    // 这时才安全地置空指针并回收 QThread 对象。
    worker_ = nullptr;
    if (thread_ != nullptr) {
        thread_->deleteLater();
        thread_ = nullptr;
    }
}

void DetectionPage::onFatal(const QString& message) {
    QMessageBox::critical(this, QStringLiteral("检测失败"), message);
}

void DetectionPage::logDetection(qint64 imageId, const QString& fileName, const QString& result,
                                 const QString& fileFormat, int width, int height,
                                 double inferenceMs, double totalMs,
                                 const QVector<Detection>& detections, const QString& error) {
    // 每图一条摘要：谁、哪张图、多大、多慢、检出几个、各类别几个。
    // 失败时 Logger::logDetection 会同时投一条到 error.log —— 现场只看
    // 错误日志就能知道是哪张图、什么原因。
    QStringList classNames;
    classNames.reserve(detections.size());
    for (const Detection& detection : detections) classNames << detection.className;

    DetectionLogFields fields;
    fields.imageId = static_cast<int>(imageId);
    fields.fileName = fileName;
    fields.fileFormat = fileFormat;
    fields.width = width;
    fields.height = height;
    fields.confThreshold = defaultConf_;
    fields.model = modelLabel();
    fields.device = deviceName();
    fields.inferenceMs = inferenceMs;
    fields.totalMs = totalMs;
    fields.detections = detections.size();
    fields.counts = classCounts(classNames);
    fields.operatorName =
        mw_->db().getSetting(QString::fromLatin1(kKeyOperator), QString()).toString();
    fields.result = result;
    fields.error = error;
    Logger::instance().logDetection(fields);
}

// -- 显示 --------------------------------------------------------------------

void DetectionPage::onSelectImage(int row) {
    if (row < 0 || row >= items_.size()) return;
    current_ = row;
    loadCurrentImage();
}

void DetectionPage::loadCurrentImage() {
    if (current_ < 0 || current_ >= items_.size()) return;
    const qint64 imageId = items_.at(current_).imageId;

    const QVariantMap record = mw_->repo().getImage(imageId);
    if (record.isEmpty()) return;

    // 优先用缓存：解码结果还在内存里，省一次几百毫秒的 JPEG 解码。
    QImage image = previewCache_.value(imageId);
    if (image.isNull()) {
        // 优先展示图（DICOM/TIFF 只有展示图能看）；没有再退回原图
        // （普通位图可以直接看）。
        const QString previewPath = mw_->repo().imageAbsPath(record, true);
        if (!previewPath.isEmpty()) image = loadPreview(previewPath);
    }
    if (image.isNull()) {
        const QString originalPath = mw_->repo().imageAbsPath(record, false);
        if (!originalPath.isEmpty()) image = loadPreview(originalPath);
    }
    if (image.isNull()) {
        imageView_->clear();
        lblInfo_->setText(QStringLiteral("该影像暂无展示图"));
        return;
    }

    imageView_->setImage(image);
    refreshDefects(imageId);
    updateInfo(record);
}

void DetectionPage::updateInfo(const QVariantMap& record) {
    const QString status = record.value(QStringLiteral("detect_status")).toString();
    const QHash<QString, StatusStyle> styles = detectStatusStyles();
    const QString statusLabel = styles.contains(status) ? styles.value(status).label : status;

    const std::optional<int> width = optInt(record, QStringLiteral("width"));
    const std::optional<int> height = optInt(record, QStringLiteral("height"));
    const std::optional<int> defectCount = optInt(record, QStringLiteral("defect_count"));
    const QString format = record.value(QStringLiteral("file_format")).toString();
    const qint64 imageId = record.value(QStringLiteral("image_id")).toLongLong();

    // 「暂无展示图」与「未配置模型」都是**状态提示**，不该被这行常规信息
    // 立刻冲掉 —— 但加载成功后就该被冲掉。
    lblInfo_->setText(QStringLiteral("文件：%1　|　格式：%2　|　尺寸：%3×%4　|　"
                                     "缺陷数：%5　|　状态：%6　|　影像ID：%7")
                          .arg(record.value(QStringLiteral("file_name")).toString(),
                               format.isEmpty() ? QStringLiteral("-") : format,
                               width.has_value() ? QString::number(*width) : QStringLiteral("-"),
                               height.has_value() ? QString::number(*height) : QStringLiteral("-"),
                               defectCount.has_value() ? QString::number(*defectCount)
                                                       : QStringLiteral("0"),
                               statusLabel)
                          .arg(imageId));
}

void DetectionPage::refreshDefects(qint64 imageId) {
    defects_ = mw_->repo().listDefects(imageId);

    tableDefects_->setRowCount(defects_.size());
    // 面板固定 360px、5 列，按权重分配比 Stretch 更稳：Stretch 会把
    // 「面积(px²)」这种数字列挤到需要横向滚动的程度。
    fitColumns(tableDefects_, QVector<double>{2.2, 1.15, 0.7, 1.25, 0.8}, 52, 16);

    QVector<Overlay> overlays;
    overlays.reserve(defects_.size());

    for (int row = 0; row < defects_.size(); ++row) {
        const QVariantMap& defect = defects_.at(row);
        const std::optional<double> confidence = optDouble(defect, QStringLiteral("confidence"));
        const std::optional<int> level = optInt(defect, QStringLiteral("severity_level"));
        const std::optional<double> area = optDouble(defect, QStringLiteral("defect_area"));
        const QString className = defect.value(QStringLiteral("class_name")).toString();
        const QString color =
            colorForLabel(optId(defect, QStringLiteral("class_id")), className);

        setCell(row, 0, className, color);
        setCell(row, 1, confidence.has_value()
                           ? QStringLiteral("%1%").arg(*confidence * 100.0, 0, 'f', 1)
                           : QStringLiteral("-"));
        // 「未定级」和「0 级」是两回事：前者是还没判，后者是合格。
        setCell(row, 2, level.has_value() ? QStringLiteral("%1级").arg(*level)
                                          : QStringLiteral("未定级"));
        setCell(row, 3, area.has_value() ? QString::number(*area, 'f', 0) : QStringLiteral("-"));
        setCell(row, 4, defect.value(QStringLiteral("source")).toString() ==
                                 QLatin1String(SOURCE_MANUAL)
                             ? QStringLiteral("人工")
                             : QStringLiteral("AI"));

        overlays.append(overlayFor(defect));
    }

    lblDefectCount_->setText(QStringLiteral("%1 个").arg(defects_.size()));
    imageView_->setOverlays(overlays);
    // 选中的索引要显式清掉：重检后 overlays 整个换了一份，旧索引会指向
    // 另一个缺陷 —— 高亮的框和表格里点的那一行对不上，比不高亮更难查。
    imageView_->setSelectedIndex(-1);

    // 顺带给出等级建议。
    // ⚠️ judgeImage **只算不落库**（等级要人工点选确认），所以这里随便调，
    //    不用担心「看一眼就改了库」。
    try {
        const JudgementResult judgement = mw_->repo().judgeImage(imageId);
        lblGrade_->setText(QStringLiteral("按当前评定规则建议等级：<b>%1</b>（可在人工复查页调整）")
                               .arg(judgement.grade));
    } catch (const std::exception&) {
        // 没选评定配置 / 规则表为空时 judgeImage 会抛。这不是错误 ——
        // 只是「给不出建议」。
        lblGrade_->setText(QString());
    }
}

Overlay DetectionPage::overlayFor(const QVariantMap& defect) const {
    Overlay overlay;
    overlay.x1 = defect.value(QStringLiteral("x_min")).toDouble();
    overlay.y1 = defect.value(QStringLiteral("y_min")).toDouble();
    overlay.x2 = defect.value(QStringLiteral("x_max")).toDouble();
    overlay.y2 = defect.value(QStringLiteral("y_max")).toDouble();
    overlay.hasBox = true;
    overlay.color = colorForLabel(optId(defect, QStringLiteral("class_id")),
                                  defect.value(QStringLiteral("class_name")).toString());

    const std::optional<double> confidence = optDouble(defect, QStringLiteral("confidence"));
    const QString className = defect.value(QStringLiteral("class_name")).toString();
    // 置信度只留两位小数：三位在框标签那么大的地方根本看不清，还挤掉类别名。
    overlay.label = confidence.has_value()
                        ? QStringLiteral("%1 %2").arg(className).arg(*confidence, 0, 'f', 2)
                        : className;
    // 人工补录/修正的框用虚线，和 AI 的实线框一眼能分开。
    overlay.dashed = defect.value(QStringLiteral("source")).toString() ==
                     QLatin1String(SOURCE_MANUAL);
    return overlay;
}

void DetectionPage::setCell(int row, int col, const QString& text, const QString& color) {
    auto* item = new QTableWidgetItem(text);
    if (!color.isEmpty()) item->setForeground(QBrush(QColor(color)));
    // tooltip = 全文：数字列被截断时（「92.3456%」→「92.3%」）还能看全。
    item->setToolTip(text);
    tableDefects_->setItem(row, col, item);
}

void DetectionPage::clearDefectTable() {
    tableDefects_->setRowCount(0);
    lblDefectCount_->setText(QStringLiteral("0 个"));
    defects_.clear();
    lblGrade_->setText(QString());
}

void DetectionPage::onDefectCellClicked(int row, int column) {
    Q_UNUSED(column);
    imageView_->setSelectedIndex(row);
}

void DetectionPage::onBoxSelected(int index) {
    if (index >= 0 && index < tableDefects_->rowCount()) tableDefects_->selectRow(index);
}

void DetectionPage::gotoReview() {
    if (current_ < 0 || current_ >= items_.size()) {
        QMessageBox::information(this, QStringLiteral("提示"), QStringLiteral("请先选择一张图片。"));
        return;
    }
    mw_->gotoReviewImage(items_.at(current_).imageId);
}

void DetectionPage::exportCurrent() {
    if (current_ < 0 || current_ >= items_.size()) {
        QMessageBox::information(this, QStringLiteral("提示"), QStringLiteral("请先选择一张图片。"));
        return;
    }

    const qint64 imageId = items_.at(current_).imageId;
    const QVariantMap record = mw_->repo().getImage(imageId);
    if (record.isEmpty()) {
        QMessageBox::warning(this, QStringLiteral("导出失败"), QStringLiteral("影像记录不存在。"));
        return;
    }

    // listDefects 返回 QVector<QVariantMap>（每行就是一条缺陷），
    // 而 buildLabelme 要的正是这个类型 —— 不要退化成 QVariantList，
    // 那样每行会变成一个「装着 map 的 QVariant」，字段全取不到。
    const QVector<QVariantMap> defects = mw_->repo().listDefects(imageId, true);
    const int width = record.value(QStringLiteral("width")).toInt();
    const int height = record.value(QStringLiteral("height")).toInt();
    const QJsonObject payload = buildLabelme(
        record.value(QStringLiteral("file_name")).toString(), width, height, defects,
        /*includeDeleted=*/true);

    const QString suggested =
        mw_->paths().exportsDir() + QLatin1Char('/') +
        QFileInfo(record.value(QStringLiteral("file_name")).toString()).completeBaseName() +
        QStringLiteral(".json");
    const QString path = QFileDialog::getSaveFileName(this, QStringLiteral("导出 labelme JSON"),
                                                     suggested, QStringLiteral("JSON (*.json)"));
    if (path.isEmpty()) return;

    try {
        const QString written = writeLabelme(payload, path);
        Logger::instance().app(
            QStringLiteral("INFO"), QString::fromLatin1(kLogger),
            QStringLiteral("导出 labelme JSON image_id=%1 标注=%2 文件=%3")
                .arg(imageId)
                .arg(defects.size())
                .arg(written));
        QMessageBox::information(
            this, QStringLiteral("导出成功"),
            QStringLiteral("已写入 %1 个标注：\n%2").arg(defects.size()).arg(written));
    } catch (const std::exception& error) {
        QMessageBox::critical(this, QStringLiteral("导出失败"),
                              QString::fromUtf8(error.what()));
    }
}

}  // namespace weld
