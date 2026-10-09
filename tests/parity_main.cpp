// 数值对拍工具 —— PRD §7.4 第 3 条，P0 阶段的关键里程碑。
//
// 为什么需要它
// ------------
// 跨语言重构不可能位级一致。真正要回答的问题是：「换个语言，检测结果还准不准？」
// 靠肉眼比对几张图不算数，必须能自动判定：
//
//   1. **预处理张量** —— C++ 输出的 [1,3,H,W] 与 Python 参考的 max abs diff。
//      缩放算法的半像素对齐、权重、舍入方式，任何一处不同都会在这里暴露。
//   2. **检测框** —— 同一 session、同一 img_h/img_w，坐标差应 ≤ 1 像素、
//      置信度差 ≤ 1e-3。
//
// 用法
// ----
//   # 1) Python 侧导出黄金样本
//   python scripts/dump_golden.py data/images/a.dcm -o gold/a
//
//   # 2) C++ 侧比对
//   weld_parity --gold gold/a
//   weld_parity --gold gold/a --tolerance 0.008   # 张量容差（默认 2/255）
//
// 退出码：0 = 全部在容差内；1 = 超差；2 = 样本格式不对 / 读不出来。
//
// ⚠️ 黄金样本由 Python 侧生成，本工具**只读不生成** —— 否则两边共用同一套
//    误差就失去了对拍意义。
#include <QByteArray>
#include <QCommandLineParser>
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTextStream>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>

#include "core/decode.h"
#include "core/infer.h"
#include "core/preprocess.h"

using namespace weld;

namespace {

/// 张量容差：默认 2/255，容忍最后一位的舍入差异。
constexpr double kDefaultTensorTolerance = 2.0 / 255.0;
/// 检测框坐标容差（像素）。
constexpr double kBoxTolerancePx = 1.0;
/// 置信度容差。
constexpr double kScoreTolerance = 1e-3;

QTextStream& out() {
    static QTextStream stream(stdout);
    return stream;
}

QTextStream& err() {
    static QTextStream stream(stderr);
    return stream;
}

/// 一份黄金样本。
struct Golden {
    QString imagePath;
    QString tensorPath;    ///< images.f32（[1,3,H,W] float32，小端）
    QString metaPath;      ///< meta.json
    int canvasH = 0;
    int canvasW = 0;
    int imgH = 0;
    int imgW = 0;
    QJsonObject meta;
};

/// 读一个 .f32 原始张量。
QByteArray readRawF32(const QString& path, qint64 expectedBytes) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) return {};
    if (file.size() != expectedBytes) {
        err() << QStringLiteral("张量文件大小不符：%1（期望 %2 字节，实际 %3）")
                     .arg(path)
                     .arg(expectedBytes)
                     .arg(file.size());
        return {};
    }
    return file.readAll();
}

/// 比对两份同形张量，返回 max abs diff。
double maxAbsDiff(const QByteArray& a, const QByteArray& b) {
    if (a.size() != b.size() || a.isEmpty()) return std::numeric_limits<double>::infinity();
    const auto* pa = reinterpret_cast<const float*>(a.constData());
    const auto* pb = reinterpret_cast<const float*>(b.constData());
    const size_t count = size_t(a.size()) / sizeof(float);
    double worst = 0.0;
    for (size_t i = 0; i < count; ++i) worst = std::max(worst, std::fabs(double(pa[i]) - double(pb[i])));
    return worst;
}

/// 从 meta.json 里读检测框（Python 侧导出的 ground truth）。
struct RefBox {
    QString className;
    double confidence = 0.0;
    double x1 = 0.0, y1 = 0.0, x2 = 0.0, y2 = 0.0;
};

QVector<RefBox> refBoxes(const QJsonObject& meta) {
    QVector<RefBox> boxes;
    for (const QJsonValue& value : meta.value(QStringLiteral("detections")).toArray()) {
        const QJsonObject entry = value.toObject();
        const QJsonArray box = entry.value(QStringLiteral("box")).toArray();
        if (box.size() < 4) continue;
        RefBox ref;
        ref.className = entry.value(QStringLiteral("class_name")).toString();
        ref.confidence = entry.value(QStringLiteral("confidence")).toDouble();
        ref.x1 = box.at(0).toDouble();
        ref.y1 = box.at(1).toDouble();
        ref.x2 = box.at(2).toDouble();
        ref.y2 = box.at(3).toDouble();
        boxes.append(ref);
    }
    return boxes;
}

/// 一次配对的坐标偏差（各边取最大，再取 x/y 的最大）。
double cornerDistance(double rx1, double ry1, double rx2, double ry2,
                      double gx1, double gy1, double gx2, double gy2) {
    const double dx = std::max(std::fabs(rx1 - gx1), std::fabs(rx2 - gx2));
    const double dy = std::max(std::fabs(ry1 - gy1), std::fabs(ry2 - gy2));
    return std::max(dx, dy);
}

/// 比对检测框。
///
/// 配对方式：**按坐标最近邻 + 每个实际框只能用一次**，配对后逐对严格
/// 校验类别、置信度、坐标容差。
///
/// 为什么不能「两边都按置信度降序，第 i 个对第 i 个」：
/// 两侧的 confidence 都是 4 位小数（`round(score, 4)`），实测有大量几乎
/// 相等的并列框（差 1e-4 量级）。并列框谁在前取决于图内 NMS 的输出次序，
/// 而输入张量只要差 1 LSB（两边都落在 2/255 容差内），NMS 的并列次序就
/// 可能互换 —— 逐位配对会报出上百 px 的**假偏差**（实测 166.7px，而同一
/// 批框的中位偏差只有 0.043px）。这类互换不携带任何信息，拿它判失败是误报。
///
/// 为什么最近邻配对不会掩盖真问题：
///   - 框数仍先按总数比对，不等直接判失败；
///   - 「唯一使用」保证不会把同一个实际框重复配给多个参考框，
///     所以漏检/多检都会变成「有参考框配不上」；
///   - 配对后仍逐对检查类别、|Δconf|、坐标容差。「所有框整体偏移」这种
///     真 bug 下，每个参考框的**最近**候选也偏了同样的量，每一对都仍会
///     超差。最近邻配对只解决并列歧义，不放松任何容差。
bool compareBoxes(const QVector<RefBox>& expected, const QVector<Detection>& actual,
                  double boxTolerance, double scoreTolerance, QString* report) {
    QStringList lines;
    bool ok = true;

    if (expected.size() != actual.size()) {
        ok = false;
        lines << QStringLiteral("    框数不一致：期望 %1，实际 %2").arg(expected.size()).arg(actual.size());
    }

    // 按参考框的置信度降序处理，让配对顺序可复现（贪心 + 固定顺序 = 确定）。
    QVector<int> refOrder(expected.size());
    for (int i = 0; i < expected.size(); ++i) refOrder[i] = i;
    std::stable_sort(refOrder.begin(), refOrder.end(), [&expected](int a, int b) {
        return expected.at(a).confidence > expected.at(b).confidence;
    });

    QVector<bool> used(actual.size(), false);
    double worstBox = 0.0;
    double worstScore = 0.0;
    int unmatchedRefs = 0;
    int crossMatches = 0;  // 配到的不是同位下标 —— 并列互换的个数

    for (const int refIndex : refOrder) {
        const RefBox& ref = expected.at(refIndex);
        int best = -1;
        double bestDistance = std::numeric_limits<double>::max();
        for (int k = 0; k < actual.size(); ++k) {
            if (used.at(k)) continue;
            const Detection& cand = actual.at(k);
            const double distance = cornerDistance(ref.x1, ref.y1, ref.x2, ref.y2,
                                                  cand.x1, cand.y1, cand.x2, cand.y2);
            if (distance < bestDistance) {
                bestDistance = distance;
                best = k;
            }
        }
        if (best < 0) {
            ++unmatchedRefs;
            continue;
        }
        used[best] = true;
        if (best != refIndex) ++crossMatches;
        const Detection& got = actual.at(best);
        // 最坏偏差按**配对后**统计 —— 用同下标统计会把并列互换算成
        // 上百 px 的假偏差。
        worstBox = std::max(worstBox, bestDistance);
        worstScore = std::max(worstScore, std::fabs(ref.confidence - got.confidence));
        if (ref.className != got.className) {
            ok = false;
            lines << QStringLiteral("    类别不一致：期望 %1，实际 %2")
                         .arg(ref.className, got.className);
        }
    }

    const int unmatchedActuals = int(std::count(used.cbegin(), used.cend(), false));
    if (unmatchedRefs > 0 || unmatchedActuals > 0) {
        ok = false;
        lines << QStringLiteral("    未能全部配对：参考框剩 %1 个未配上，实际框剩 %2 个未被配上")
                     .arg(unmatchedRefs)
                     .arg(unmatchedActuals);
    }

    if (worstBox > boxTolerance) {
        ok = false;
        lines << QStringLiteral("    最大坐标偏差 %1 px > 容差 %2 px")
                     .arg(worstBox, 0, 'f', 3)
                     .arg(boxTolerance, 0, 'f', 3);
    }
    if (worstScore > scoreTolerance) {
        ok = false;
        lines << QStringLiteral("    最大置信度偏差 %1 > 容差 %2")
                     .arg(worstScore, 0, 'f', 6)
                     .arg(scoreTolerance, 0, 'g', 3);
    }

    *report = QStringLiteral("框 %1 个，最大坐标偏差 %2 px，最大置信度偏差 %3%4")
                  .arg(expected.size())
                  .arg(worstBox, 0, 'f', 3)
                  .arg(worstScore, 0, 'f', 6)
                  .arg(lines.isEmpty() ? QString()
                                       : QStringLiteral("\n") + lines.join(QLatin1Char('\n')));
    if (crossMatches > 0) {
        *report += QStringLiteral("\n    （%1 对并列框两侧次序不同，已按坐标就近配对）").arg(crossMatches);
    }
    return ok;
}

/// 单个样本的结论。三态而不是 bool —— 「没比成」和「比出超差」必须分开。
enum class SampleVerdict {
    InTolerance,   ///< 通过
    OutOfTolerance,///< 真·数值不一致
    Blocked,       ///< 压根没法对拍（如缺 GDCM 解不了 .dcm）
};

/// 比对单个样本。
///
/// ⚠️ `decodeImage` 对无法解码的格式会**抛** `DecodeError`。缺 GDCM 时
///    `.dcm` 必然抛，而 `DecodeError` 不是 `std::exception` 子类，直接往外
///    传播会变成 `std::terminate` —— 实测一个 `.dcm` 样本就把整轮对拍
///    带崩（abort 134），前面已经跑完的样本结果全丢。所以这里必须兜住。
SampleVerdict checkSample(const Golden& golden, double tensorTolerance, double boxTolerance,
                          double scoreTolerance, const QString& modelPath,
                          double confThreshold) {
    out() << QStringLiteral("  样本：%1").arg(QFileInfo(golden.imagePath).fileName()) << Qt::endl;

    // --- 1) 预处理 ---
    QFile imageFile(golden.imagePath);
    if (!imageFile.open(QIODevice::ReadOnly)) {
        err() << QStringLiteral("  读不了原图：%1").arg(golden.imagePath) << Qt::endl;
        return SampleVerdict::Blocked;
    }
    DetectorPreprocess preprocess;
    PreprocessResult batch;
    try {
        const DecodedImage decoded = decodeImage(imageFile.readAll(),
                                                 QFileInfo(golden.imagePath).fileName());
        batch = preprocess.process(decoded.image);
    } catch (const DecodeError& error) {
        err() << QStringLiteral("    ✗ 解码失败：%1").arg(error.message()) << Qt::endl;
        err() << QStringLiteral("      （缺 GDCM 时压缩 DICOM 解不了；"
                                "装完 GDCM 重跑本工具）")
              << Qt::endl;
        return SampleVerdict::Blocked;
    }

    if (batch.canvasH != golden.canvasH || batch.canvasW != golden.canvasW ||
        batch.imgH != golden.imgH || batch.imgW != golden.imgW) {
        out() << QStringLiteral("    ✗ 尺寸不一致："
                                "C++ canvas %1x%2 img %3x%4 / "
                                "Python canvas %5x%6 img %7x%8")
                     .arg(batch.canvasW)
                     .arg(batch.canvasH)
                     .arg(batch.imgW)
                     .arg(batch.imgH)
                     .arg(golden.canvasW)
                     .arg(golden.canvasH)
                     .arg(golden.imgW)
                     .arg(golden.imgH)
              << Qt::endl;
        return SampleVerdict::OutOfTolerance;
    }

    const qint64 expectedBytes = qint64(3) * golden.canvasH * golden.canvasW * sizeof(float);
    const QByteArray reference = readRawF32(golden.tensorPath, expectedBytes);
    if (reference.isEmpty()) return SampleVerdict::Blocked;

    const double diff = maxAbsDiff(reference, batch.images);
    bool ok = true;
    if (diff > tensorTolerance) {
        ok = false;
        out() << QStringLiteral("    ✗ 张量 max abs diff = %1 > 容差 %2")
                     .arg(diff, 0, 'f', 6)
                     .arg(tensorTolerance, 0, 'f', 6)
              << Qt::endl;
    } else {
        out() << QStringLiteral("    ✓ 张量 max abs diff = %1（容差 %2）")
                     .arg(diff, 0, 'f', 6)
                     .arg(tensorTolerance, 0, 'f', 6)
              << Qt::endl;
    }

    // --- 2) 检测框 ---
    const QVector<RefBox> expected = refBoxes(golden.meta);
    if (expected.isEmpty()) {
        out() << QStringLiteral("    · 样本不含检测框（只对拍了预处理）") << Qt::endl;
        return ok ? SampleVerdict::InTolerance : SampleVerdict::OutOfTolerance;
    }
    if (modelPath.isEmpty()) {
        out() << QStringLiteral("    · 未提供 --model，跳过检测框比对") << Qt::endl;
        return ok ? SampleVerdict::InTolerance : SampleVerdict::OutOfTolerance;
    }

    OnnxDetector detector(modelPath);
    const QVector<Detection> actual = detector.detect(batch, confThreshold);

    QString report;
    const bool boxesOk = compareBoxes(expected, actual, boxTolerance, scoreTolerance, &report);
    out() << QStringLiteral("    %1 %2")
                 .arg(boxesOk ? QStringLiteral("✓") : QStringLiteral("✗"), report)
          << Qt::endl;
    return (ok && boxesOk) ? SampleVerdict::InTolerance : SampleVerdict::OutOfTolerance;
}

}  // namespace

int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    QCoreApplication::setApplicationName(QStringLiteral("weld_parity"));

    QCommandLineParser parser;
    parser.setApplicationDescription(
        QStringLiteral("数值对拍：比对 C++ 与 Python 参考实现的预处理张量与检测框"));
    parser.addHelpOption();
    parser.addPositionalArgument(
        QStringLiteral("gold-dir"),
        QStringLiteral("黄金样本目录，或单个样本目录（含 meta.json）"),
        QStringLiteral("[gold-dir]"));
    // --gold 是文档里承诺的写法，同时保留位置参数便于 shell 补全。
    const QCommandLineOption goldOption(
        QStringLiteral("gold"),
        QStringLiteral("黄金样本目录（等价于位置参数）"), QStringLiteral("dir"));
    parser.addOption(goldOption);
    const QCommandLineOption toleranceOption(
        {QStringLiteral("t"), QStringLiteral("tensor-tolerance")},
        QStringLiteral("张量 max abs diff 容差（默认 2/255 ≈ 0.00784）"),
        QStringLiteral("value"));
    const QCommandLineOption boxOption(
        QStringLiteral("box-tolerance"), QStringLiteral("检测框坐标容差（像素，默认 1.0）"),
        QStringLiteral("value"));
    const QCommandLineOption scoreOption(
        QStringLiteral("score-tolerance"), QStringLiteral("置信度容差（默认 1e-3）"),
        QStringLiteral("value"));
    const QCommandLineOption modelOption(
        QStringLiteral("model"), QStringLiteral("ONNX 模型路径（用于比对检测框）"),
        QStringLiteral("path"));
    const QCommandLineOption confOption(
        QStringLiteral("conf"), QStringLiteral("置信度阈值（默认取样本 meta 里的值，缺省 0.25）"),
        QStringLiteral("value"));
    parser.addOptions({toleranceOption, boxOption, scoreOption, modelOption, confOption});
    parser.process(app);

    // --gold 优先，其次位置参数。
    QString root = parser.value(goldOption);
    if (root.isEmpty() && !parser.positionalArguments().isEmpty())
        root = parser.positionalArguments().first();
    if (root.isEmpty()) {
        err() << QStringLiteral("缺少黄金样本目录（用 --gold <目录>）") << Qt::endl;
        parser.showHelp(2);
        return 2;
    }

    const double tensorTolerance =
        parser.isSet(QStringLiteral("tensor-tolerance")) ? parser.value(toleranceOption).toDouble()
                                      : kDefaultTensorTolerance;
    const double boxTolerance =
        parser.isSet(QStringLiteral("box-tolerance")) ? parser.value(boxOption).toDouble() : kBoxTolerancePx;
    const double scoreTolerance =
        parser.isSet(QStringLiteral("score-tolerance")) ? parser.value(scoreOption).toDouble() : kScoreTolerance;
    const QString modelPath = parser.value(modelOption);

    // 收集样本：给定目录若是单样本（直接有 meta.json），就用它；
    // 否则把每个子目录当成一个样本。
    QVector<Golden> samples;
    if (QFileInfo::exists(root + QStringLiteral("/meta.json"))) {
        samples.append({root,
                        root + QStringLiteral("/images.f32"),
                        root + QStringLiteral("/meta.json"),
                        0, 0, 0, 0, {}});
    } else {
        const QStringList entries =
            QDir(root).entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
        for (const QString& entry : entries) {
            const QString dir = root + QLatin1Char('/') + entry;
            samples.append({dir,
                            dir + QStringLiteral("/images.f32"),
                            dir + QStringLiteral("/meta.json"),
                            0, 0, 0, 0, {}});
        }
    }
    if (samples.isEmpty()) {
        err() << QStringLiteral("在 %1 下没找到任何样本（需要 <dir>/meta.json）").arg(root) << Qt::endl;
        return 2;
    }

    int failed = 0;
    int blocked = 0;
    int checked = 0;
    out() << QStringLiteral("数值对拍：%1 个样本").arg(samples.size()) << Qt::endl;
    out() << QStringLiteral("容差：张量 %1 / 框 %2 px / 置信度 %3")
                 .arg(tensorTolerance, 0, 'f', 6)
                 .arg(boxTolerance, 0, 'f', 3)
                 .arg(scoreTolerance, 0, 'g', 3)
          << Qt::endl;

    for (Golden& sample : samples) {
        QFile metaFile(sample.metaPath);
        if (!metaFile.open(QIODevice::ReadOnly)) {
            err() << QStringLiteral("  读不了 %1").arg(sample.metaPath) << Qt::endl;
            ++failed;
            continue;
        }
        sample.meta = QJsonDocument::fromJson(metaFile.readAll()).object();
        const QJsonObject size = sample.meta.value(QStringLiteral("size")).toObject();
        sample.canvasW = size.value(QStringLiteral("canvas_w")).toInt();
        sample.canvasH = size.value(QStringLiteral("canvas_h")).toInt();
        sample.imgW = size.value(QStringLiteral("img_w")).toInt();
        sample.imgH = size.value(QStringLiteral("img_h")).toInt();
        // 原图路径：优先 meta **顶层**的绝对路径；否则用样本目录里的 image.*。
        //
        // ⚠️ `image_path` 是 meta 的顶层字段，**不在** `size` 子对象里 ——
        //    dump_golden.py 就是这么写的。曾经误从 `size` 里取，导致真实
        //    样本一律报「找不到原图」，而合成样本（把 image_path 塞进 size）
        //    恰好能过，于是这个错配一直没被发现。两处都读，兼容旧样本。
        sample.imagePath = sample.meta.value(QStringLiteral("image_path")).toString();
        if (sample.imagePath.isEmpty()) {
            sample.imagePath = size.value(QStringLiteral("image_path")).toString();
        }
        if (sample.imagePath.isEmpty() || !QFileInfo::exists(sample.imagePath)) {
            const QString dir = QFileInfo(sample.metaPath).absolutePath();
            const QStringList found = QDir(dir).entryList(
                {QStringLiteral("image.*")}, QDir::Files, QDir::Name);
            sample.imagePath = found.isEmpty() ? QString() : dir + QLatin1Char('/') + found.first();
        }

        double threshold = parser.isSet(QStringLiteral("conf")) ? parser.value(confOption).toDouble() : 0.25;
        threshold = sample.meta.value(QStringLiteral("conf_threshold")).toDouble(threshold);

        if (sample.imagePath.isEmpty()) {
            err() << QStringLiteral("  样本 %1 找不到原图（meta 里的 image_path 不存在，"
                                    "目录里也没有 image.*）")
                         .arg(sample.metaPath)
                  << Qt::endl;
            ++failed;
            continue;
        }
        ++checked;
        const SampleVerdict verdict = checkSample(
            sample, tensorTolerance, boxTolerance, scoreTolerance, modelPath, threshold);
        if (verdict == SampleVerdict::OutOfTolerance) {
            ++failed;
        } else if (verdict == SampleVerdict::Blocked) {
            ++blocked;
        }
    }

    out() << Qt::endl;
    // 「数值超差」和「没法对拍」必须分开报：缺 GDCM 时 .dcm 解不了，
    // 那不是数值不一致，但也不能当成通过 —— 它压根没比过。
    const int compared = checked - blocked;
    if (failed == 0 && blocked == 0) {
        out() << QStringLiteral("对拍通过：%1 个样本全部在容差内").arg(checked) << Qt::endl;
        return 0;
    }
    if (failed == 0) {
        out() << QStringLiteral("对拍部分完成：%1 / %2 个样本在容差内，%3 个无法对拍")
                     .arg(compared)
                     .arg(checked)
                     .arg(blocked)
              << Qt::endl;
        out() << QStringLiteral("⚠️ 有样本没比上（通常是缺 GDCM，.dcm 解不了），"
                                "不能据此宣称「结果与 Python 版一致」。")
              << Qt::endl;
        return 1;
    }
    out() << QStringLiteral("对拍失败：%1 / %2 个样本超差")
                 .arg(failed)
                 .arg(compared)
          << Qt::endl;
    if (blocked > 0) {
        out() << QStringLiteral("另有 %1 个样本无法对拍（通常是缺 GDCM，.dcm 解不了）。")
                     .arg(blocked)
              << Qt::endl;
    }
    out() << QStringLiteral("⚠️ 在对拍通过之前，不要宣称「结果与 Python 版一致」。") << Qt::endl;
    return 1;
}