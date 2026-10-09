# 界面翻译（Prompt §3.4 设置页 / §八 M7）
#
# 源语言是**中文**：界面文案直接以中文写在 tr(...) 里。
# 因此 `zh-CN` 不需要翻译文件（恒等映射），只有 `zh-TW` / `en` 需要。
#
# ## 怎么改文案
#
#     1. 改源码里的 tr("...")
#     2. 跑 `cmake --build build --target translations` 重新提取 .ts
#     3. 用 Qt Linguist 或文本编辑器补 <translation>
#     4. 重新构建（lrelease 会自动把 .ts 编成 .qm）
#
# ## 文件
#
#     weldinspector_zh_TW.ts   繁体中文
#     weldinspector_en.ts      英文
#
# ## ⚠️ 为什么 zh-CN 没有 .ts
#
# 源语言不需要翻译文件。给它建一份空 .ts 只会让人以为「这里也要维护」，
# 而实际永远用不到 —— 没有翻译器时 Qt 直接用源码里的中文原文。
#
# ## ⚠️ 未覆盖的范围
#
# 「智能评片 / 历史任务 / 日志 / 设置」这几个管理页的文案大量使用
# `QStringLiteral` 而不是 `tr()`，因此不在提取范围内。本次只覆盖
# **人工复核与 DR 评片子系统**（工具栏 / 画布 / 属性面板 / 复核操作 /
# DICOM Tag 查看器）以及主窗口的导航与菜单。
# 要让管理页也支持多语言，得先把那些 QStringLiteral 改成 tr()。
