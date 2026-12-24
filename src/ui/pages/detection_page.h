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

struct QueueItem {
    qint64 imageId = 0;
    QString path;
    QString fileName;
    QString status;
    QString error;
};

struct ImportParams {
    QString sourceType;
    QString imageType;
    double conf = 0.25;
    QString standardNo;
    std::optional<qint64> settingsId;
};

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

class DetectionPage : public QWidget {
    Q_OBJECT

public:
    explicit DetectionPage(MainWindow* owner, QWidget* parent = nullptr);
    ~DetectionPage() override;

    // 通知模型加载状态
    void setModelReady(bool ready, const QString& message = QString());

    // 设置默认置信度阈值（来自 app_setting）
    void setDefaultThreshold(double value);

public slots:
    // 打开导入对话框并在确认后导入
    void openImportDialog();
    // 对 pending/failed 的图片跑一批后台推理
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
    // QThread::finished：线程真的停了，收指针 + 回收线程对象
    void onThreadFinished();
    void gotoReview();

private:
    void buildUi();
    QWidget* buildDefectPanel();

    // 从 app_setting 读默认参数，填进导入对话框的初始值
    void reloadSettingsIntoForm();

    void importFiles(const QStringList& files, const ImportParams& params);
    void refreshList();
    void loadCurrentImage();
    void updateInfo(const QVariantMap& record);
    void refreshDefects(qint64 imageId);
    void clearDefectTable();
    Overlay overlayFor(const QVariantMap& defect) const;
    void setCell(int row, int col, const QString& text, const QString& color = QString());

    // 把一张图的检测结果写进检测日志（detect.log）
    void logDetection(qint64 imageId, const QString& fileName, const QString& result,
                      const QString& fileFormat, int width, int height, double inferenceMs,
                      double totalMs, const QVector<Detection>& detections,
                      const QString& error);

    // 名称@版本；没登记模型时返回空串（日志里显示 -）
    QString modelLabel() const;
    // 当前推理用的 provider，检测日志里要能看出这台机器是 CPU 还是 GPU
    QString deviceName() const;
    void updateDetectButton();

    MainWindow* mw_ = nullptr;

    QPushButton* btnImport_ = nullptr;
    QPushButton* btnClear_ = nullptr;
    QCheckBox* locateWelds_ = nullptr;
    QPushButton* btnDetect_ = nullptr;
    QPushButton* btnCancel_ = nullptr;
    QPushButton* btnReview_ = nullptr;
    QLabel* lblProgress_ = nullptr;
    QLabel* lblInfo_ = nullptr;
    QLabel* lblDefectCount_ = nullptr;
    QLabel* lblGrade_ = nullptr;
    QProgressBar* progress_ = nullptr;
    QListWidget* listImages_ = nullptr;
    ImageView* imageView_ = nullptr;
    QTableWidget* tableDefects_ = nullptr;

    QVector<QueueItem> items_;
    int current_ = -1;
    QVector<QVariantMap> defects_;

    QHash<qint64, QImage> previewCache_;

    DetectWorker* worker_ = nullptr;
    QThread* thread_ = nullptr;
    double batchStarted_ = 0.0;
    bool batchCanceled_ = false;

    bool modelReady_ = false;
    double defaultConf_ = 0.25;
    QString defaultImageType_;
    QString defaultSourceType_;
    QString defaultStandardNo_;
    qint64 defaultSettingsId_ = 0;
};

struct StatusStyle {
    QString label;
    QString color;
};

// 状态 -> 展示信息
QHash<QString, StatusStyle> detectStatusStyles();

}
