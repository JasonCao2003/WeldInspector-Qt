// 智能评片页。
//
// 对应 Python 版 weldinspector/ui/pages/detection_page.py，行为逐条对齐。
//
// 三栏布局：左侧图片列表 / 中间图像 / 右侧缺陷列表。
// 框坐标一律用**原图像素**，画框与缩放换算交给 ImageView —— 本页不做任何
// 坐标变换。
//
// ⚠️ **线程边界**：DetectWorker 在工作线程里跑，槽函数全在 GUI 线程
//    （跨线程自动 queued）。因此：
//      * 收到的 QImage 只是隐式共享的一份拷贝，存展示图/取尺寸都在
//        GUI 线程做，绝不在 worker 线程里碰它；
//      * 所有 QWidget 的读写只在 GUI 线程；
//      * DetectorPreprocess 由本页持有（worker 只存指针），必须活得比
//        worker 久 —— 所以是成员变量而不是栈上临时对象。
#pragma once

#include <QDialog>
#include <QHash>
#include <QImage>
#include <QThread>
#include <QVariantMap>
#include <QVector>
#include <QWidget>

#include <memory>
#include <optional>

#include "core/infer.h"
#include "core/preprocess.h"
#include "ui/image_view.h"
#include "ui/workers.h"

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QListWidget;
class QProgressBar;
class QPushButton;
class QTableWidget;

namespace weld {

class MainWindow;

/// 待检测队列里的一项。
///
/// ⚠️ `status` 不是 image_record.detect_status 的全部取值：queued /
///    detecting 是**只有界面上有**的中间态（对应 Python 的字面量）。
struct QueueItem {
    qint64 imageId = 0;
    QString path;      ///< 磁盘上的绝对路径（worker 从这里读文件）
    QString fileName;  ///< 只用于显示与日志
    QString status;
    QString error;     ///< 失败原因，同时进 item 的 tooltip
};

/// 导入对话框填回来的本次检测参数。
struct ImportParams {
    QString sourceType;
    QString imageType;
    double conf = 0.25;
    QString standardNo;
    std::optional<qint64> settingsId;
};

/// 导入图片对话框：选文件 + 填本次检测用的参数。
class ImportDialog : public QDialog {
    Q_OBJECT

public:
    ImportDialog(const QVector<QVariantMap>& models, const QVector<QVariantMap>& standards,
                 const QVector<QVariantMap>& settings, double defaultConf,
                 const QString& defaultImageType, const QString& defaultSourceType,
                 const QString& defaultStandardNo, qint64 defaultSettingsId,
                 QWidget* parent = nullptr);

    QStringList files() const { return m_files; }
    ImportParams params() const;

private slots:
    void addFiles();
    void addDirectory();
    void removeSelected();

private:
    void appendPaths(const QStringList& paths);
    void refreshFiles();

    QStringList m_files;

    QListWidget* listFiles_ = nullptr;
    QPushButton* btnAddFiles_ = nullptr;
    QPushButton* btnAddDir_ = nullptr;
    QPushButton* btnRemove_ = nullptr;
    QComboBox* cmbSource_ = nullptr;
    QComboBox* cmbImageType_ = nullptr;
    QDoubleSpinBox* spinConf_ = nullptr;
    QComboBox* cmbStandard_ = nullptr;
    QComboBox* cmbSettings_ = nullptr;
    QCheckBox* chkKeep_ = nullptr;
};

/// 智能评片页。
class DetectionPage : public QWidget {
    Q_OBJECT

public:
    explicit DetectionPage(MainWindow* owner, QWidget* parent = nullptr);
    /// 必须显式声明：析构函数定义在 .cpp 里，因为要先把推理线程收干净
    /// ——QThread 在运行中被析构会直接 abort（用户在检测中关程序就会踩到）。
    ~DetectionPage() override;

    /// 通知模型加载状态。
    ///
    /// @param ready  模型是否可用。false 时禁用「开始智能评定」并清空
    ///               图像视图 —— 让用户一眼看出「现在跑不了」。
    /// @param message ready=false 时显示在底部信息栏的原因。
    void setModelReady(bool ready, const QString& message = QString());

    /// 设置默认置信度阈值（来自 app_setting）。导入对话框与检测都用它。
    void setDefaultThreshold(double value);

    /// 导出当前影像的缺陷为 labelme JSON（菜单 / 「导出」按钮入口）。
    ///
    /// 与 Python 的 `_export_current` 对齐；复查页存在时由 MainWindow
    /// 优先转给复查页（那份数据含全部人工修正）。
    void exportCurrent();

public slots:
    /// 打开导入对话框并在确认后导入。
    void openImportDialog();
    /// 对 pending/failed 的图片跑一批后台推理。
    void startDetect();

private slots:
    void clearItems();
    void cancelDetect();
    void onSelectImage(int row);
    void onDefectCellClicked(int row, int column);
    void onBoxSelected(int index);
    void onItemStarted(int index, int total, const QString& fileName);
    void onItemDone(int index, qint64 imageId, QVector<Detection> detections,
                    QImage decodedImage, QString fileType, QVariantMap metadata,
                    double elapsedMs);
    void onItemFailed(int index, const QString& fileName, const QString& reason,
                      double elapsedMs);
    void onAllDone(int ok, int failed, int defectTotal);
    void onFatal(const QString& message);
    /// QThread::finished：线程真的停了，收指针 + 回收线程对象。
    void onThreadFinished();
    void gotoReview();

private:
    void buildUi();
    QWidget* buildDefectPanel();

    /// 从 app_setting 读默认参数，填进导入对话框的初始值。
    void reloadSettingsIntoForm();

    void importFiles(const QStringList& files, const ImportParams& params);
    void refreshList();
    void loadCurrentImage();
    void updateInfo(const QVariantMap& record);
    void refreshDefects(qint64 imageId);
    void clearDefectTable();
    Overlay overlayFor(const QVariantMap& defect) const;
    void setCell(int row, int col, const QString& text, const QString& color = QString());

    /// 把一张图的检测结果写进检测日志（detect.log）。
    void logDetection(qint64 imageId, const QString& fileName, const QString& result,
                      const QString& fileFormat, int width, int height, double inferenceMs,
                      double totalMs, const QVector<Detection>& detections,
                      const QString& error);

    /// ``名称@版本``；没登记模型时返回空串（日志里显示 ``-``）。
    QString modelLabel() const;
    /// 当前推理用的 provider，检测日志里要能看出这台机器是 CPU 还是 GPU。
    QString deviceName() const;
    void updateDetectButton();

    MainWindow* mw_ = nullptr;

    // -- 控件 -------------------------------------------------------------
    QPushButton* btnImport_ = nullptr;
    QPushButton* btnClear_ = nullptr;
    QPushButton* btnDetect_ = nullptr;
    QPushButton* btnCancel_ = nullptr;
    QPushButton* btnReview_ = nullptr;
    QPushButton* btnExport_ = nullptr;
    QLabel* lblProgress_ = nullptr;
    QLabel* lblInfo_ = nullptr;
    QLabel* lblDefectCount_ = nullptr;
    QLabel* lblGrade_ = nullptr;
    QProgressBar* progress_ = nullptr;
    QListWidget* listImages_ = nullptr;
    ImageView* imageView_ = nullptr;
    QTableWidget* tableDefects_ = nullptr;

    // -- 数据 -------------------------------------------------------------
    QVector<QueueItem> items_;
    int current_ = -1;  ///< items_ 下标，-1 表示未选中
    QVector<QVariantMap> defects_;

    /// 已解码图的缓存：image_id -> QImage。
    ///
    /// 存展示图时刚解出来的图已经在内存里了，再从磁盘读一遍 JPEG 是白花
    /// 几百毫秒。⚠️ 这里存的是**隐式共享**的引用计数副本，不是 worker
    ///    线程正在写的那块 buffer。
    QHash<qint64, QImage> previewCache_;

    // -- 线程 -------------------------------------------------------------
    /// 预处理器。**必须**比 worker 活得久（worker 只存指针），
    /// 所以是成员变量。
    DetectorPreprocess preprocess_;
    DetectWorker* worker_ = nullptr;
    QThread* thread_ = nullptr;
    double batchStarted_ = 0.0;
    bool batchCanceled_ = false;

    // -- 默认参数 ---------------------------------------------------------
    bool modelReady_ = false;
    double defaultConf_ = 0.25;
    QString defaultImageType_;
    QString defaultSourceType_;
    QString defaultStandardNo_;
    qint64 defaultSettingsId_ = 0;
};

/// 状态的展示信息（中文名 + 颜色）。
struct StatusStyle {
    QString label;
    QString color;
};

/// 状态 -> 展示信息。与 Python 的 `_STATUS_STYLE` 一一对应。
///
/// ⚠️ **queued / detecting 不在 image_record.detect_status 的取值里**，
///    它们只是界面上的中间态（导入队列 / 推理中）。单独维护这张表，
///    就是为了不让「库里存的状态」与「界面上正显示的状态」混成一团。
QHash<QString, StatusStyle> detectStatusStyles();

}  // namespace weld
