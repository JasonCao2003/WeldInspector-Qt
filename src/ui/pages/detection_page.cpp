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
#include "db/repository.h"
#include "ui/defect_names.h"
#include "ui/infer_palette.h"
#include "ui/main_window.h"

namespace weld {
namespace {

constexpr const char* kLogger = "weldinspector.ui.pages.detection_page";

constexpr const char* kStatusQueued = "queued";

// 表里没有的状态用它兜底（显示原始串，便于一眼看出脏数据）
const QString& fallbackStatusLabel() {
    static const QString value = QStringLiteral("未知状态");
    return value;
}

// 三态取值辅助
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

}

QHash<QString, StatusStyle> detectStatusStyles() {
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


ImportDialog::ImportDialog(const QVector<QVariantMap>& models,
                           const QVector<QVariantMap>& standards,
                           const QVector<QVariantMap>& settings, double defaultConf,
                           const QString& defaultImageType, const QString& defaultSourceType,
                           const QString& defaultStandardNo, qint64 defaultSettingsId,
                           QWidget* parent)
    : QDialog(parent) {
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
    spinConf_->setDecimals(6);
    spinConf_->setToolTip(QStringLiteral("Faster R-CNN 使用置信度阈值，AA-CLIP 使用校准的图像阈值"));
    spinConf_->setValue(defaultConf);
    form->addRow(QStringLiteral("检测阈值"), spinConf_);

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

    chkKeep_ = new QCheckBox(QStringLiteral("导入后不清空已导入列表"), this);
    chkKeep_->setChecked(true);
    chkKeep_->setToolTip(QStringLiteral("导入始终是追加到当前列表，不清空已有条目。"));
    form->addRow(QString(), chkKeep_);
    layout->addLayout(form);

    auto* buttons = new QDialogButtonBox(
        QDialogButtonBox::StandardButton::Ok | QDialogButtonBox::StandardButton::Cancel, this);
    if (QPushButton* ok = buttons->button(QDialogButtonBox::Ok)) {
        ok->setText(QStringLiteral("确认"));
    }
    if (QPushButton* cancel = buttons->button(QDialogButtonBox::Cancel)) {
        cancel->setText(QStringLiteral("取消"));
    }
    connect(buttons, &QDialogButtonBox::accepted, this, &ImportDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &ImportDialog::reject);
    layout->addWidget(buttons);
}

void ImportDialog::addFiles() {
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

    const QStringList suffixes = imageSuffixes();
    QStringList found;
    QDirIterator it(directory, QDir::Files | QDir::NoDotAndDotDot,
                        QDirIterator::Subdirectories);
    while (it.hasNext()) {
        const QString path = it.next();
        if (suffixes.contains(QStringLiteral(".") + QFileInfo(path).suffix().toLower()))
            found << path;
    }
    found.sort();
    appendPaths(found);
}

void ImportDialog::appendPaths(const QStringList& paths) {
    for (const QString& path : paths) {
        if (m_files.contains(path)) continue;
        m_files << path;
    }
    refreshFiles();
}

void ImportDialog::removeSelected() {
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


DetectionPage::DetectionPage(MainWindow* owner, QWidget* parent)
    : QWidget(parent), mw_(owner) {
    Q_ASSERT(mw_ != nullptr);
    buildUi();
    reloadSettingsIntoForm();
    setModelReady(false, QStringLiteral("未配置模型"));
}

DetectionPage::~DetectionPage() {
    if (thread_ != nullptr && thread_->isRunning()) {
        if (worker_ != nullptr) worker_->cancel();
        thread_->quit();
        thread_->wait();
    }
}

void DetectionPage::buildUi() {
    auto* root = new QVBoxLayout(this);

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
    locateWelds_ = new QCheckBox(QStringLiteral("先定位焊缝"), this);
    locateWelds_->setChecked(!mw_->paths().resolveOnnx("weld_obb.onnx").isEmpty());
    locateWelds_->setToolTip(QStringLiteral("全图逐条定位并裁正焊缝后检测缺陷。已裁好的焊缝图请取消勾选。"));
    bar->addWidget(locateWelds_);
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

    auto* splitter = new QSplitter(Qt::Orientation::Horizontal, this);

    listImages_ = new QListWidget(this);
    listImages_->setFixedWidth(210);
    splitter->addWidget(listImages_);

    imageView_ = new ImageView(this);
    imageView_->setDrawEnabled(false);
    splitter->addWidget(imageView_);

    splitter->addWidget(buildDefectPanel());
    splitter->setStretchFactor(1, 1);
    splitter->setSizes({210, 900, 360});
    root->addWidget(splitter, 1);

    lblInfo_ = new QLabel(QStringLiteral("请先导入图片"), this);
    lblInfo_->setStyleSheet(QStringLiteral("color:#606266;padding:4px;"));
    root->addWidget(lblInfo_);

    connect(listImages_, &QListWidget::currentRowChanged, this, &DetectionPage::onSelectImage);
    connect(imageView_, &ImageView::boxSelected, this, &DetectionPage::onBoxSelected);
}

QWidget* DetectionPage::buildDefectPanel() {
    auto* panel = new QWidget(this);
    panel->setMinimumWidth(360);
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
    tableDefects_->setHorizontalHeaderLabels({QStringLiteral("类别"), QStringLiteral("检测分数"),
                                             QStringLiteral("等级"), QStringLiteral("超标"),
                                             QStringLiteral("来源")});
    tableDefects_->verticalHeader()->setVisible(false);
    tableDefects_->setSelectionBehavior(QAbstractItemView::SelectionBehavior::SelectRows);
    tableDefects_->setSelectionMode(QAbstractItemView::SelectionMode::SingleSelection);
    tableDefects_->setEditTriggers(QAbstractItemView::EditTrigger::NoEditTriggers);
    tableDefects_->setHorizontalScrollBarPolicy(Qt::ScrollBarPolicy::ScrollBarAlwaysOff);
    tableDefects_->setVerticalScrollMode(QAbstractItemView::ScrollMode::ScrollPerPixel);
    {
        QHeaderView* header = tableDefects_->horizontalHeader();
        header->setSectionResizeMode(QHeaderView::ResizeToContents);
        header->setStretchLastSection(true);
    }
    layout->addWidget(tableDefects_, 1);
    connect(tableDefects_, &QTableWidget::cellClicked, this, &DetectionPage::onDefectCellClicked);

    lblGrade_ = new QLabel(QString(), panel);
    lblGrade_->setWordWrap(true);
    layout->addWidget(lblGrade_);

    auto* btnRow = new QHBoxLayout();
    btnReview_ = new QPushButton(QStringLiteral("人工复核"), panel);
    btnRow->addWidget(btnReview_);
    layout->addLayout(btnRow);


    connect(btnReview_, &QPushButton::clicked, this, &DetectionPage::gotoReview);

    return panel;
}

void DetectionPage::reloadSettingsIntoForm() {
    Database& db = mw_->db();
    defaultConf_ = mw_->detector() ? mw_->detector()->imageThreshold() : -1.0;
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
        lblInfo_->setText(message.isEmpty() ? QStringLiteral("模型已就绪，请导入焊缝图像") : message);
    }
}

void DetectionPage::setDefaultThreshold(double value) {
    defaultConf_ = value;
}

void DetectionPage::updateDetectButton() {
    btnDetect_->setEnabled(modelReady_ && !items_.isEmpty());
}


// ❗ 收集待导入文件和评定参数，确认后交给 importFiles 逐张登记。
void DetectionPage::openImportDialog() {
    ImportDialog dialog(mw_->repo().listModels(), mw_->repo().listStandards(),
                        mw_->repo().listSettings(), defaultConf_, defaultImageType_,
                        defaultSourceType_, defaultStandardNo_, defaultSettingsId_, this);
    if (dialog.exec() != QDialog::DialogCode::Accepted) return;
    const ImportParams params = dialog.params();
    defaultConf_ = params.conf;
    importFiles(dialog.files(), params);
}

// ❗ 复制原图到数据目录，探测尺寸并创建待检测的 image_record，再用返回的 image_id 建立界面队列项。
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
        try {
            const StoredFile stored = repo.storeOriginal(path);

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
        const QString label =
            it != styles.constEnd() ? it->label
                                    : (item.status.isEmpty() ? fallbackStatusLabel() : item.status);
        const QString color = it != styles.constEnd() ? it->color : QStringLiteral("#909399");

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


// ❗ 封装影像任务、检测阈值和类别映射，将 DetectWorker 移入 QThread，并连接进度、成功和失败回调。
void DetectionPage::startDetect() {
    if (thread_ != nullptr && thread_->isRunning()) return;
    if (thread_ != nullptr) onThreadFinished();
    if (!mw_->isModelReady()) {
        QMessageBox::warning(this, QStringLiteral("无模型"),
                             QStringLiteral("请先到「设置」页配置并加载 ONNX 模型。"));
        return;
    }

    const auto locatorPath=mw_->paths().resolveOnnx("weld_obb.onnx");
    if (locateWelds_->isChecked() && locatorPath.isEmpty()) {
        QMessageBox::warning(this,QStringLiteral("缺少定位模型"),QStringLiteral("请在设置中导入 weld_obb.onnx 和同名 JSON。"));
        return;
    }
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

    QHash<QString, int> classIdMap;
    const QMap<QString, qint64> names = mw_->repo().classNameMap();
    for (auto it = names.cbegin(); it != names.cend(); ++it)
        classIdMap.insert(it.key(), int(it.value()));

    worker_ = new DetectWorker(mw_->detector(), jobs, defaultConf_,
                               classIdMap);

    thread_ = new QThread(this);
    if (locateWelds_->isChecked()) worker_->setLocatorPath(locatorPath);
    locateWelds_->setEnabled(false);
    worker_->moveToThread(thread_);
    connect(thread_, &QThread::started, worker_, &DetectWorker::run);

    connect(worker_, &DetectWorker::itemStarted, this, &DetectionPage::onItemStarted);
    connect(worker_, &DetectWorker::itemDone, this, &DetectionPage::onItemDone);
    connect(worker_, &DetectWorker::itemFailed, this, &DetectionPage::onItemFailed);
    connect(worker_, &DetectWorker::allDone, this, &DetectionPage::onAllDone);
    connect(worker_, &DetectWorker::fatal, this, &DetectionPage::onFatal);

    connect(worker_, &DetectWorker::allDone, thread_, &QThread::quit, Qt::DirectConnection);
    connect(thread_, &QThread::finished, worker_, &QObject::deleteLater);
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
    return mw_->detector()->providers();
}

void DetectionPage::cancelDetect() {
    if (worker_ == nullptr) return;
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

// ❗ 在界面线程保存原尺寸预览，更新影像格式、尺寸、元数据和状态，再按 image_id 替换 AI 缺陷并刷新计数。
void DetectionPage::onItemDone(int index, qint64 imageId, QVector<Detection> detections,
                               QImage decodedImage, QString fileType, QVariantMap metadata,
                               double elapsedMs) {
    if (index < 0 || index >= items_.size()) return;
    QueueItem& item = items_[index];
    item.status = QString::fromLatin1(STATUS_COMPLETED);

    Repository& repo = mw_->repo();
    const int width = decodedImage.width();
    const int height = decodedImage.height();

    try {
        const QString previewRel = repo.storePreview(imageId, decodedImage);

        QVariantMap fields;
        fields.insert(QStringLiteral("preview_path"), previewRel);
        fields.insert(QStringLiteral("file_format"), fileType);
        fields.insert(QStringLiteral("width"), width);
        fields.insert(QStringLiteral("height"), height);
        fields.insert(QStringLiteral("resolution"),
                      QStringLiteral("%1×%2").arg(width).arg(height));
        fields.insert(QStringLiteral("detect_status"), QString::fromLatin1(STATUS_COMPLETED));
        fields.insert(QStringLiteral("metadata"), metadata);
        repo.updateImage(imageId, fields);

        const double inferenceMs = detections.isEmpty() ? 0.0 : detections.first().inferenceMs;
        const QVariantMap model = repo.activeModel();
        repo.replaceAiDefects(imageId, detections, optId(model, QStringLiteral("model_id")),
                              model.value(QStringLiteral("version")).toString(), defaultConf_,
                              inferenceMs);
        repo.refreshDefectCount(imageId);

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
    if (current_ >= 0 && items_.at(current_).imageId == imageId) loadCurrentImage();

    logDetection(imageId, item.fileName, QStringLiteral("OK"), fileType, width, height,
                 detections.isEmpty() ? 0.0 : detections.first().inferenceMs, elapsedMs,
                 detections, QString());
}

// ❗ 接收后台单张检测失败的原因，更新队列和影像状态并写入检测日志。
void DetectionPage::onItemFailed(int index, const QString& fileName, const QString& reason,
                                 double elapsedMs) {
    if (index < 0 || index >= items_.size()) return;
    QueueItem& item = items_[index];
    item.status = QString::fromLatin1(STATUS_FAILED);
    item.error = reason;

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
    lblProgress_->setText(QStringLiteral("完成：成功 %1 张%2，共标记 %3 个异常区域")
                              .arg(ok)
                              .arg(failed > 0 ? QStringLiteral("，失败 %1 张").arg(failed)
                                              : QString())
                              .arg(defectTotal));
    updateDetectButton();
    btnCancel_->setEnabled(false);
    if (locateWelds_) locateWelds_->setEnabled(true);

    Logger::instance().logBatchDone(ok, failed, defectTotal, nowMs() - batchStarted_,
                                    batchCanceled_);

}

void DetectionPage::onThreadFinished() {
    QThread* sender = qobject_cast<QThread*>(this->sender());
    if (sender != nullptr && sender != thread_) return;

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

    QImage image = previewCache_.value(imageId);
    if (image.isNull()) {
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

    lblInfo_->setText(QStringLiteral("文件：%1　|　格式：%2　|　尺寸：%3×%4　|　"
                                     "异常区域数：%5　|　状态：%6　|　影像ID：%7")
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

    QVector<Overlay> overlays;
    overlays.reserve(defects_.size());

    for (int row = 0; row < defects_.size(); ++row) {
        const QVariantMap& defect = defects_.at(row);
        const std::optional<double> confidence = optDouble(defect, QStringLiteral("confidence"));
        const std::optional<int> level = optInt(defect, QStringLiteral("severity_level"));
        const std::optional<int> overLimit = optInt(defect, QStringLiteral("is_over_limit"));
        const QString className = defect.value(QStringLiteral("class_name")).toString();
        const QString color =
            colorForLabel(optId(defect, QStringLiteral("class_id")), className);

        setCell(row, 0, defectDisplayName(className), color);
        setCell(row, 1, confidence.has_value()
                           ? QStringLiteral("%1%").arg(*confidence * 100.0, 0, 'f', 1)
                           : QStringLiteral("-"));
        setCell(row, 2, level.has_value() ? QStringLiteral("%1级").arg(*level)
                                          : QStringLiteral("未定级"));
        setCell(row, 3, overLimit.has_value()
                           ? (*overLimit != 0 ? QStringLiteral("是") : QStringLiteral("否"))
                           : QStringLiteral("-"),
                overLimit.value_or(0) != 0 ? QStringLiteral("#EF4444") : QString());
        setCell(row, 4, sourceLabel(defect.value(QStringLiteral("source")).toString()));

        overlays.append(overlayFor(defect));
    }

    lblDefectCount_->setText(QStringLiteral("%1 个").arg(defects_.size()));
    imageView_->setOverlays(overlays);
    imageView_->setSelectedIndex(-1);

    try {
        const JudgementResult judgement = mw_->repo().judgeImage(imageId);
        lblGrade_->setText(QStringLiteral("按当前评定规则建议等级：<b>%1</b>（可在人工复核页调整）")
                               .arg(judgement.grade));
    } catch (const std::exception&) {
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
    overlay.label = confidence.has_value()
                        ? QStringLiteral("%1 %2")
                              .arg(defectDisplayName(className))
                              .arg(*confidence, 0, 'f', 2)
                        : defectDisplayName(className);
    const QString source = defect.value(QStringLiteral("source")).toString();
    overlay.dashed = source == QLatin1String(SOURCE_MANUAL) ||
                     source == QLatin1String(SOURCE_REVIEW);
    return overlay;
}

void DetectionPage::setCell(int row, int col, const QString& text, const QString& color) {
    auto* item = new QTableWidgetItem(text);
    if (!color.isEmpty()) item->setForeground(QBrush(QColor(color)));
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

// ❗ 取选中队列项的 image_id，通过主窗口打开对应的人工复核记录。
void DetectionPage::gotoReview() {
    if (current_ < 0 || current_ >= items_.size()) {
        QMessageBox::information(this, QStringLiteral("提示"), QStringLiteral("请先选择一张图片。"));
        return;
    }
    mw_->gotoReviewImage(items_.at(current_).imageId);
}


}
