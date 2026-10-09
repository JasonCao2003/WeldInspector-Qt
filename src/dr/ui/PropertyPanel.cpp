#include "dr/ui/PropertyPanel.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QListWidget>
#include <QPushButton>
#include <QRadioButton>
#include <QTabWidget>
#include <QVBoxLayout>

#include "dr/core/PixelSpacing.h"

namespace weld::dr {
namespace {

/// 评片标准候选值。
///
/// 来源：截图的「标准」下拉 + 工业 DR 现场常用标准。
/// ⚠️ **这是 M1 的硬编码值。** M7 落地配置化（config/default.json），
///    届时这里改成读配置文件 + 用户覆盖。
QStringList reviewStandards() {
    return {
        QStringLiteral("NB/T 47013.2-2015"),
        QStringLiteral("NB/T 47013.3-2015"),
        QStringLiteral("NB/T 47013.4-2015"),
        QStringLiteral("NB/T 47013.5-2015"),
        QStringLiteral("NB/T 47013.6-2015"),
        QStringLiteral("NB/T 47014-2015"),
        QStringLiteral("GB/T 3323.1-2019"),
        QStringLiteral("GB/T 3323.2-2019"),
        QStringLiteral("GB/T 3323.3-2019"),
        QStringLiteral("GB/T 3323.4-2019"),
        QStringLiteral("GB/T 3323.5-2019"),
        QStringLiteral("ASME V"),
        QStringLiteral("ISO 17636-2"),
        QStringLiteral("JB/T 4730-1994"),
        QStringLiteral("TSG Z7001-2015"),
    };
}

/// 界面语言候选（显示名，与 AppLanguage::candidates() 一一对应）。
///
/// ⚠️ 下拉框里放的是**显示名**（「繁體中文」），传出去的是**代码**
///    （zh-TW）。把显示名当键用的话，切一次语言或者改一次显示名，
///    QSettings 里存的值就再也对不上了。
QStringList languageDisplayNames() {
    return {QStringLiteral("简体中文"), QStringLiteral("繁體中文"), QStringLiteral("English")};
}

/// 语言代码 → 下拉框里显示的**显示名**。
///
/// ⚠️ 下拉框里放显示名、QSettings 里存代码是刻意的：显示名随译文变
///    （今天叫「繁體中文」，明天可能改），而代码是稳定的。两者之间
///    必须有一处明确的映射，否则「设置里存的是 繁體中文 还是 zh-TW」
///    会变成一个谁也说不清的问题。
QString displayNameForCode(const QString& code) {
    if (code == QLatin1String("zh-TW")) return QStringLiteral("繁體中文");
    if (code == QLatin1String("en")) return QStringLiteral("English");
    return QStringLiteral("简体中文");
}

}  // namespace

PropertyPanel::PropertyPanel(QWidget* parent) : QWidget(parent) { buildUi(); }

// -- 构建 --------------------------------------------------------------------

void PropertyPanel::buildUi() {
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    tabs_ = new QTabWidget(this);
    tabs_->addTab(buildReviewTab(), tr("评片信息"));
    tabs_->addTab(buildImageTab(), tr("图片工具"));
    tabs_->addTab(buildSettingsTab(), tr("设置"));
    layout->addWidget(tabs_);
}

QGroupBox* PropertyPanel::buildCounterBox(const QString& title, QLabel** valueLabel) {
    auto* box = new QGroupBox(title, this);
    auto* layout = new QVBoxLayout(box);
    layout->setContentsMargins(8, 4, 8, 8);

    auto* value = new QLabel(QStringLiteral("0"), box);
    // 大号数字：截图里那两个孤零零的计数就是这个样式。
    QFont font = value->font();
    font.setPointSize(20);
    font.setBold(true);
    value->setFont(font);
    value->setAlignment(Qt::AlignCenter);

    layout->addWidget(value);
    *valueLabel = value;
    return box;
}

QWidget* PropertyPanel::buildReviewTab() {
    auto* page = new QWidget(this);
    auto* layout = new QVBoxLayout(page);
    layout->setContentsMargins(8, 8, 8, 8);
    layout->setSpacing(10);

    // -- 标准 --------------------------------------------------------------
    auto* form = new QFormLayout;
    form->setLabelAlignment(Qt::AlignRight | Qt::AlignVCenter);
    form->setFormAlignment(Qt::AlignTop);
    form->setFieldGrowthPolicy(QFormLayout::ExpandingFieldsGrow);

    comboStandard_ = new QComboBox(page);
    // 可编辑：现场可能有企业内控标准，Prompt §3.6 也要求对话框里的标准框可编辑。
    comboStandard_->setEditable(true);
    comboStandard_->addItems(reviewStandards());
    comboStandard_->setToolTip(tr("评片依据的标准"));
    form->addRow(tr("标准"), comboStandard_);

    // -- 结论 --------------------------------------------------------------
    auto* verdictBox = new QGroupBox(tr("结论"), page);
    auto* verdictLayout = new QHBoxLayout(verdictBox);
    verdictLayout->setContentsMargins(8, 4, 8, 8);
    radioQualified_ = new QRadioButton(tr("合格"), verdictBox);
    radioUnqualified_ = new QRadioButton(tr("不合格"), verdictBox);
    radioQualified_->setChecked(true);  ///< 默认合格：多数片子的常态
    radioQualified_->setToolTip(tr("本图评定为合格"));
    radioUnqualified_->setToolTip(tr("本图评定为不合格"));
    verdictLayout->addWidget(radioQualified_);
    verdictLayout->addWidget(radioUnqualified_);
    verdictLayout->addStretch(1);
    form->addRow(tr("判定"), verdictBox);

    layout->addLayout(form);

    // -- 两个计数区 --------------------------------------------------------
    auto* counters = new QHBoxLayout;
    counters->setSpacing(8);
    counters->addWidget(buildCounterBox(tr("缺陷标记"), &labelDefectCount_), 1);
    counters->addWidget(buildCounterBox(tr("不合项"), &labelNonConformCount_), 1);
    layout->addLayout(counters);

    layout->addStretch(1);

    connect(comboStandard_, &QComboBox::currentTextChanged, this,
            &PropertyPanel::standardChanged);
    connect(radioQualified_, &QRadioButton::toggled, this, [this](bool checked) {
        if (checked) emit qualifiedChanged(true);
    });
    connect(radioUnqualified_, &QRadioButton::toggled, this, [this](bool checked) {
        if (checked) emit qualifiedChanged(false);
    });

    return page;
}

QWidget* PropertyPanel::buildImageTab() {
    auto* page = new QWidget(this);
    auto* layout = new QVBoxLayout(page);
    layout->setContentsMargins(8, 8, 8, 8);
    layout->setSpacing(8);

    auto* form = new QFormLayout;
    form->setLabelAlignment(Qt::AlignRight | Qt::AlignVCenter);
    form->setFieldGrowthPolicy(QFormLayout::ExpandingFieldsGrow);

    const auto makeValue = [page](const QString& placeholder) {
        auto* label = new QLabel(placeholder, page);
        label->setTextInteractionFlags(Qt::TextSelectableByMouse);
        return label;
    };

    labelSize_ = makeValue(tr("—"));
    labelBitDepth_ = makeValue(tr("—"));
    labelSpacing_ = makeValue(tr("—"));
    labelWindowLevel_ = makeValue(tr("—"));
    labelDensity_ = makeValue(tr("未标定"));

    form->addRow(tr("图像尺寸"), labelSize_);
    form->addRow(tr("位深"), labelBitDepth_);
    form->addRow(tr("像素间距"), labelSpacing_);
    form->addRow(tr("当前 W/L"), labelWindowLevel_);
    // ⚠️ 这一行曾是「黑度读数」，但电子黑度计工具已随工具栏裁剪移除，
    //    再也没有任何地方会产生读数。留在界面上的话，用户会一直等一个
    //    永远不出现的数字。改为显示「黑度的前提条件是否具备」——
    //    这正是 setDensityReading 现在唯一会写入的内容。
    form->addRow(tr("黑度可用性"), labelDensity_);
    layout->addLayout(form);

    layout->addWidget(new QLabel(tr("标注列表"), page));

    listAnnotations_ = new QListWidget(page);
    listAnnotations_->setToolTip(tr("点击定位到画布上的对应标注"));
    layout->addWidget(listAnnotations_, 1);

    connect(listAnnotations_, &QListWidget::currentRowChanged, this,
            &PropertyPanel::annotationSelected);

    return page;
}

QWidget* PropertyPanel::buildSettingsTab() {
    auto* page = new QWidget(this);
    auto* layout = new QVBoxLayout(page);
    layout->setContentsMargins(8, 8, 8, 8);
    layout->setSpacing(8);

    auto* form = new QFormLayout;
    form->setLabelAlignment(Qt::AlignRight | Qt::AlignVCenter);
    form->setFieldGrowthPolicy(QFormLayout::ExpandingFieldsGrow);

    checkDark_ = new QCheckBox(tr("深色"), page);
    checkDark_->setChecked(true);
    checkDark_->setToolTip(tr("暗环境读片建议保持深色"));
    form->addRow(tr("主题"), checkDark_);

    comboLanguage_ = new QComboBox(page);
    comboLanguage_->addItems(languageDisplayNames());
    comboLanguage_->setToolTip(tr("切换界面语言（重启后生效）"));
    form->addRow(tr("语言"), comboLanguage_);

    spinSpacing_ = new QDoubleSpinBox(page);
    spinSpacing_->setDecimals(3);
    spinSpacing_->setRange(0.001, 10.0);
    spinSpacing_->setSingleStep(0.01);
    spinSpacing_->setValue(PixelSpacing::kDefaultMillimeters);
    spinSpacing_->setSuffix(tr(" mm/px"));
    spinSpacing_->setToolTip(tr("未从 DICOM 读到间距时的默认像素间距"));
    form->addRow(tr("默认间距"), spinSpacing_);

    checkCrosshair_ = new QCheckBox(tr("显示十字光标"), page);
    checkCrosshair_->setChecked(true);
    form->addRow(QString(), checkCrosshair_);

    checkRuler_ = new QCheckBox(tr("同步标尺"), page);
    checkRuler_->setToolTip(tr("在画布边缘显示 mm 刻度尺"));
    form->addRow(QString(), checkRuler_);

    layout->addLayout(form);

    auto* shortcuts = new QPushButton(tr("查看 / 自定义快捷键"), page);
    shortcuts->setToolTip(tr("列出全部快捷键并允许自定义"));
    layout->addWidget(shortcuts);
    layout->addStretch(1);

    connect(checkDark_, &QCheckBox::toggled, this, &PropertyPanel::darkThemeChanged);
    connect(comboLanguage_, &QComboBox::currentTextChanged, this,
            &PropertyPanel::languageChanged);
    connect(spinSpacing_, &QDoubleSpinBox::valueChanged, this,
            &PropertyPanel::defaultPixelSpacingChanged);
    connect(checkCrosshair_, &QCheckBox::toggled, this,
            &PropertyPanel::crosshairVisibleChanged);
    connect(checkRuler_, &QCheckBox::toggled, this, &PropertyPanel::rulerSyncChanged);
    connect(shortcuts, &QPushButton::clicked, this, &PropertyPanel::shortcutsRequested);

    return page;
}

// -- 外部页签 ----------------------------------------------------------------

int PropertyPanel::insertExternalTab(int index, const QString& title, QWidget* page) {
    // ⚠️ page 为空必须提前返回：QTabWidget::insertTab(负索引, nullptr, ...)
    //    会把**上一个**页签移除掉，静默丢掉内置页签。
    if (page == nullptr) return -1;

    // ⚠️ addTab 会 reparent —— 上层不该再持有 page 的所有权，
    //    否则析构时二次释放。
    const int clamped = qBound(0, index, tabs_->count());
    tabs_->insertTab(clamped, page, title);
    ++externalTabCount_;
    return clamped;
}

void PropertyPanel::setCurrentTab(int index) {
    if (index < 0 || index >= tabs_->count()) return;
    tabs_->setCurrentIndex(index);
}

int PropertyPanel::currentTab() const { return tabs_->currentIndex(); }

// -- 评片信息 ----------------------------------------------------------------

QString PropertyPanel::standard() const { return comboStandard_->currentText(); }

QStringList PropertyPanel::standards() const {
    QStringList out;
    for (int i = 0; i < comboStandard_->count(); ++i) {
        out << comboStandard_->itemText(i);
    }
    return out;
}

void PropertyPanel::setStandard(const QString& standard) {
    if (standard.isEmpty() || comboStandard_->currentText() == standard) return;
    // ⚠️ 区分「已在候选里」与「不在」：不在时要 insert 而不是只 setCurrentText，
    //    否则企业内控标准会被 silently 丢掉。
    const int index = comboStandard_->findText(standard);
    if (index >= 0) {
        comboStandard_->setCurrentIndex(index);
    } else {
        comboStandard_->addItem(standard);
        comboStandard_->setCurrentText(standard);
    }
}

bool PropertyPanel::isQualified() const { return radioQualified_->isChecked(); }

void PropertyPanel::setQualified(bool qualified) {
    (qualified ? radioQualified_ : radioUnqualified_)->setChecked(true);
}

void PropertyPanel::setDefectCount(int count) {
    labelDefectCount_->setText(QString::number(std::max(0, count)));
}

void PropertyPanel::setNonConformCount(int count) {
    labelNonConformCount_->setText(QString::number(std::max(0, count)));
}

// -- 图片工具 ----------------------------------------------------------------

void PropertyPanel::setImage(const ImageData* image) {
    if (image == nullptr || image->isNull()) {
        labelSize_->setText(tr("—"));
        labelBitDepth_->setText(tr("—"));
        labelSpacing_->setText(tr("—"));
        return;
    }
    labelSize_->setText(tr("%1 × %2 px").arg(image->width()).arg(image->height()));
    labelBitDepth_->setText(tr("%1 bit").arg(image->bitDepth()));
    labelSpacing_->setText(image->spacing().toDisplayString());
}

void PropertyPanel::setWindowLevel(int windowWidth, int windowLevel) {
    labelWindowLevel_->setText(tr("W:%1 L:%2").arg(windowWidth).arg(windowLevel));
}

void PropertyPanel::setDensityReading(const QString& text) {
    labelDensity_->setText(text.isEmpty() ? tr("未测量") : text);
}

void PropertyPanel::setAnnotationLabels(const QStringList& labels) {
    const int previous = listAnnotations_->currentRow();
    listAnnotations_->clear();
    listAnnotations_->addItems(labels);
    if (previous >= 0 && previous < labels.size()) {
        listAnnotations_->setCurrentRow(previous);
    }
}

int PropertyPanel::selectedAnnotation() const { return listAnnotations_->currentRow(); }

// -- 设置 --------------------------------------------------------------------

bool PropertyPanel::isDarkTheme() const { return checkDark_->isChecked(); }

void PropertyPanel::setDarkTheme(bool dark) { checkDark_->setChecked(dark); }

QString PropertyPanel::language() const { return comboLanguage_->currentText(); }

void PropertyPanel::setLanguage(const QString& language) {
    if (language.isEmpty()) return;

    // 显示名与代码都收：显示名是下拉框里的值，代码是设置里存的。
    // 只认一种的话，调用方得知道「这里到底要哪种」，传错就静默不生效。
    int index = comboLanguage_->findText(language);
    if (index < 0) {
        index = comboLanguage_->findText(displayNameForCode(language));
    }
    if (index >= 0) comboLanguage_->setCurrentIndex(index);
}

double PropertyPanel::defaultPixelSpacing() const { return spinSpacing_->value(); }

void PropertyPanel::setDefaultPixelSpacing(double millimeters) {
    if (millimeters > 0.0) spinSpacing_->setValue(millimeters);
}

bool PropertyPanel::isCrosshairVisible() const { return checkCrosshair_->isChecked(); }

void PropertyPanel::setCrosshairVisible(bool visible) {
    checkCrosshair_->setChecked(visible);
}

bool PropertyPanel::isRulerSyncEnabled() const { return checkRuler_->isChecked(); }

void PropertyPanel::setRulerSyncEnabled(bool enabled) { checkRuler_->setChecked(enabled); }

}  // namespace weld::dr