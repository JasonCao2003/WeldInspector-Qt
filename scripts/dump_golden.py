#!/usr/bin/env python3
"""导出数值对拍的黄金样本（PRD §7.4 第 3 条）。

在 **Python 侧**跑一遍预处理与推理，把「输入张量 + 输出框」落盘，供 C++ 侧
的 ``tests/parity_main.cpp`` 比对。两侧共用同一套代码**没有任何意义** ——
差异才是我们要测的东西。

用法::

    python scripts/dump_golden.py data/images/a.dcm data/images/b.dcm -o gold/
    python scripts/dump_golden.py data/images --recursive -o gold/

产物（每个样本一个子目录）::

    gold/a/
      images.f32   # float32 [1,3,canvas_h,canvas_w]，小端，CHW，值域 [0,1]
      meta.json    # 尺寸 / 阈值 / 检测框（ground truth）

⚠️ 张量必须**不归一化**：``(x-mean)/std`` 已在 ONNX 图内部，
   本模块只把未归一化的 ``[0,1]`` 张量交给图（与 preprocess.py 一致）。

⚠️ 依赖 numpy / onnxruntime / Pillow / pydicom / tifffile。
   这是**一次性开发工具**，不随程序分发（见 PRD 附录 A）。
"""

from __future__ import annotations

import argparse
import json
import sys
from pathlib import Path

try:
    import numpy as np
except ModuleNotFoundError as error:  # pragma: no cover - 环境问题，非代码问题
    print(
        f"缺少依赖：{error.name}\n"
        "\n"
        "这是**一次性开发工具**，只在生成黄金样本时需要 Python 环境：\n"
        "  Arch:    python -m pip install numpy pillow\n"
        "           python -m pip install onnxruntime pydicom tifffile pylibjpeg pylibjpeg-libjpeg pylibjpeg-openjpeg pylibjpeg-rle\n"
        "  Debian:  sudo apt install python3-numpy python3-pil\n"
        "\n"
        "运行时（本 C++ 程序）**不依赖**这些包。",
        file=sys.stderr,
    )
    raise SystemExit(2) from error


def _ensure_python_package_on_path() -> None:
    """把 **Python 版**的包目录加进 sys.path。

    ⚠️ `weldinspector` 包不在本目录（那是 C++ 工程），而在同级的
    `WeldInspector_pyqt/` 里。所以不能按 `__file__` 往上两级找 ——
    那会指向 C++ 工程根，根本没有这个包。

    逐个候选都试一遍，兼容三种摆法：
      1) **与 C++ 工程并列**的 `../WeldInspector_pyqt/`（当前布局）
         ⚠️ `here` 是 `.../WeldInspector_cppqt/scripts`，所以要先 `parent` 到
            C++ 工程根、再 `parent` 到两工程的公共父目录。别写成
            `here.parent / "WeldInspector_pyqt"` —— 那会指向
            `WeldInspector_cppqt/WeldInspector_pyqt`，永远不存在。
      2) `../WeldInspector_pyqt/`（本脚本被拷进 C++ 工程根的 scripts/ 时）
      3) 本目录就是 Python 工程根（把本脚本拷进 WeldInspector_pyqt 时）
    """
    here = Path(__file__).resolve().parent
    candidates = [
        here.parent.parent / "WeldInspector_pyqt",  # 两工程并列（默认布局）
        here.parent / "WeldInspector_pyqt",
        here.parent,
        here,
    ]
    for candidate in candidates:
        if (candidate / "weldinspector" / "core" / "decode.py").is_file():
            sys.path.insert(0, str(candidate))
            return
    raise SystemExit(
        "找不到 Python 版的 weldinspector 包。\n"
        "已尝试：\n"
        + "\n".join(f"  {c}" for c in candidates)
        + "\n请把本脚本放到 WeldInspector_pyqt/ 下，或用 --python-root 指定其所在目录。"
    )


def load_image(path: Path):
    """用项目自己的解码器，保证与 C++ 侧走的是同一份语义。"""
    from weldinspector.core.decode import decode_image  # noqa: PLC0415

    return decode_image(path.read_bytes(), path.name)


def dump_one(image_path: Path, out_dir: Path, model_path: Path | None,
             conf: float, min_size: int, max_size: int, divisible: int) -> dict:
    from weldinspector.core.preprocess import DetectorPreprocess  # noqa: PLC0415

    decoded = load_image(image_path)
    preprocess = DetectorPreprocess(min_size=min_size, max_size=max_size,
                                    size_divisible=divisible)
    batch = preprocess.process(decoded.image)

    out_dir.mkdir(parents=True, exist_ok=True)

    # 张量：小端 float32，CHW 连续
    tensor = np.ascontiguousarray(batch.images.astype(np.float32))
    tensor.tofile(out_dir / "images.f32")

    detections = []
    if model_path is not None:
        from weldinspector.core.infer import OnnxDetector, create_session  # noqa: PLC0415

        session = create_session(str(model_path))
        detector = OnnxDetector(session, onnx_path=str(model_path))
        found = detector.detect(batch, conf_threshold=conf)
        detections = [
            {
                "class_name": d.class_name,
                "confidence": d.confidence,
                "box": [round(d.box[0], 4), round(d.box[1], 4),
                        round(d.box[2], 4), round(d.box[3], 4)],
            }
            for d in found
        ]

    meta = {
        "image_path": str(image_path.resolve()),
        "file_name": image_path.name,
        "size": {
            "orig_w": batch.orig_width,
            "orig_h": batch.orig_height,
            "img_w": batch.img_w,
            "img_h": batch.img_h,
            "canvas_w": batch.canvas_w,
            "canvas_h": batch.canvas_h,
        },
        "conf_threshold": conf,
        "min_size": min_size,
        "max_size": max_size,
        "size_divisible": divisible,
        "tensor_bytes": int(tensor.nbytes),
        "detections": detections,
    }
    (out_dir / "meta.json").write_text(
        json.dumps(meta, ensure_ascii=False, indent=2), encoding="utf-8")

    return meta


def collect_files(target: Path, recursive: bool) -> list[Path]:
    if target.is_file():
        return [target]
    pattern = "**/*" if recursive else "*"
    return sorted(p for p in target.glob(pattern)
                  if p.is_file() and p.suffix.lower() in
                  {".jpg", ".jpeg", ".png", ".webp", ".bmp", ".tif", ".tiff",
                   ".dcm", ".dicom", ".ima"})


def main() -> int:
    parser = argparse.ArgumentParser(description="导出数值对拍黄金样本")
    parser.add_argument("inputs", nargs="+", type=Path,
                        help="图片文件或目录")
    parser.add_argument("-o", "--out", type=Path, default=Path("gold"),
                        help="输出目录")
    parser.add_argument("--model", type=Path, default=None,
                        help="ONNX 模型路径；给了才导出检测框")
    parser.add_argument("--conf", type=float, default=0.25,
                        help="置信度阈值（默认 0.25）")
    parser.add_argument("--min-size", type=int, default=640)
    parser.add_argument("--max-size", type=int, default=1024)
    parser.add_argument("--divisible", type=int, default=32)
    parser.add_argument("--recursive", action="store_true",
                        help="递归扫描子目录")
    parser.add_argument("--python-root", type=Path, default=None,
                        help="Python 版 weldinspector 包所在目录"
                             "（默认自动找同级的 WeldInspector_pyqt/）")
    args = parser.parse_args()

    if args.python_root is not None:
        if not (args.python_root / "weldinspector" / "core" / "decode.py").is_file():
            print(f"{args.python_root} 下没有 weldinspector 包", file=sys.stderr)
            return 2
        sys.path.insert(0, str(args.python_root.resolve()))
    else:
        try:
            _ensure_python_package_on_path()
        except SystemExit as error:
            print(str(error), file=sys.stderr)
            return 2

    files: list[Path] = []
    for target in args.inputs:
        files.extend(collect_files(target, args.recursive))
    if not files:
        print("没找到任何输入图片", file=sys.stderr)
        return 2

    print(f"导出 {len(files)} 个样本到 {args.out}")
    for path in files:
        # 用文件 stem 做子目录名；同名冲突时补一个短 hash
        name = path.stem[:60]
        meta = dump_one(path, args.out / name, args.model, args.conf,
                        args.min_size, args.max_size, args.divisible)
        size = meta["size"]
        print(f"  {path.name}: {size['orig_w']}x{size['orig_h']} -> "
              f"img {size['img_w']}x{size['img_h']} -> "
              f"canvas {size['canvas_w']}x{size['canvas_h']}, "
              f"{len(meta['detections'])} 个框")
    print(f"\n下一步：weld_parity --gold {args.out}"
          + (" --model <模型>" if args.model else ""))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())