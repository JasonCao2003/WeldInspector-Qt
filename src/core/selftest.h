// 环境自检（``--selftest``）—— 对应 Python 版 weldinspector/selftest.py。
//
// 给现场排查用：用户在终端跑一条命令，就知道「为什么跑不起来 / 为什么不出结果」。
// 覆盖面刻意选的都是**真出过问题**的地方：
//
//   * **推理后端** —— 装了 GPU 包但驱动/CUDA 不对时，ORT **不抛异常**，只是安静
//     退回 CPU（慢 5~10 倍却不出任何错），最容易被当成「程序卡住了」。
//   * **压缩 DICOM 解码** —— GDCM 编译时若没带 JPEG/JPEG-LS/JPEG2000/RLE，
//     现场来一张压缩片才炸，而手上现有的 DICOM 全是未压缩的。
//     所以这里**真解一张压缩片**，而不是只看库在不在。
//   * **中文字体** —— Linux 最小化安装没有 CJK 字体，界面全是方框。
//   * **模型文件** —— 没随包带上，或已被杀软隔离。
//   * **数据目录可写** —— 装到只读位置时，建库/存图/写日志会一起失败。
//   * **glibc 版本** —— Linux 产物要求 glibc ≥ 2.28。
//
// ⚠️ 结果必须落到**文件**（--selftest-json）：Windows 正式版是 GUI 子系统，
//    根本没有 stdout，print 静默返回。任何「解析 stdout 判成败」的验收逻辑都会
//    得出「全部通过」，**坏产物也能验收通过**。stdout 只是给人看的镜像。
#pragma once

#include <QJsonObject>
#include <QString>
#include <QVector>

namespace weld {

class AppPaths;
class Database;

/// 一项自检结果。
struct Check {
    QString name;
    bool ok = true;
    QString detail;
    /// 致命 = 跑不动 / 模型不可用。只有致命项才让退出码非 0。
    bool fatal = false;
};

/// 跑一遍自检。``db`` 为空时用只读连接读配置（不在用户目录留 WAL 文件）。
QVector<Check> runSelftest(const AppPaths& paths, Database* db = nullptr);

/// 把结果压成可序列化结构（--selftest-json 的内容）。
QJsonObject selftestReport(const QVector<Check>& checks);

/// 把结果格式化成人看的文本（同时打到 stdout 与日志）。
QString formatSelftest(const QVector<Check>& checks);

/// 有致命项时返回非 0，否则 0。供 main() 当退出码。
int selftestExitCode(const QVector<Check>& checks);

}  // namespace weld