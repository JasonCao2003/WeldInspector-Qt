# 单元测试与冒烟测试。
#
# 用 Qt Test（无需额外引入 Catch2，且 AUTOMOC 直接可用）。
#
# 分两类：
#   * tst_core     —— 核心算法的单测（rules / preprocess / labelme / 日志解析 /
#                    路径解析）。**不需要模型**，任何机器都能跑。
#   * tst_smoke    —— 端到端冒烟：建库 → 导入 → 落库 → 导出。模型可选用
#                    WELD_TEST_MODEL 环境变量提供；没有时跳过推理部分。

enable_testing()

find_package(Qt6 QUIET COMPONENTS Test)

if(Qt6Test_FOUND)
    add_executable(tst_aaclip tst_aaclip.cpp)
    target_link_libraries(tst_aaclip PRIVATE weldcore Qt6::Test)
    add_test(NAME aaclip COMMAND tst_aaclip)
    set_tests_properties(aaclip PROPERTIES TIMEOUT 120 ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
    # ---- 核心单测 ----
    add_executable(tst_core tst_core.cpp)
    target_link_libraries(tst_core PRIVATE weldcore Qt6::Test)
    add_test(NAME core COMMAND tst_core)
    # ⚠️ 必须离屏：tst_core 链接 weldcore（→ Qt6::Gui），QTEST_MAIN 因此建的是
    #    QGuiApplication，需要平台插件。无头环境（CI / 容器）里默认走 xcb，
    #    会直接 `could not connect to display` 崩掉。冒烟测试同理（见下）。
    set_tests_properties(core PROPERTIES TIMEOUT 120
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

    # ---- DR 评片子系统 core 单测 ----
    # 覆盖 Prompt §八点名的三块：LUT / 几何换算 / （序列化在 M5 补）。
    # 链接 weldgui —— 因为 DR 的 core 源文件编在 weldgui 里（见根 CMakeLists）。
    add_executable(tst_dr_core tst_dr_core.cpp)
    target_link_libraries(tst_dr_core PRIVATE weldgui Qt6::Test)
    add_test(NAME dr_core COMMAND tst_dr_core)
    # 同样必须离屏（链接 weldgui → Qt6::Gui，QTEST_MAIN 建 QGuiApplication）。
    set_tests_properties(dr_core PROPERTIES TIMEOUT 120
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

    # ---- DR 评片子系统 ui 层单测 ----
    # 覆盖「离屏也要能建起来」+ 坐标换算自洽 + 面板信号。
    # 这一层能抓到 tst_dr_core 抓不到的失败：控件构造期崩溃、
    # 命名空间解析错误、动作漏建、快捷键作用域配错。
    add_executable(tst_dr_gui tst_dr_gui.cpp)
    target_link_libraries(tst_dr_gui PRIVATE weldgui Qt6::Test)
    add_test(NAME dr_gui COMMAND tst_dr_gui)
    # ⚠️ 显式离屏：tst_dr_gui 会 show() 窗口，没有平台插件直接 abort。
    set_tests_properties(dr_gui PROPERTIES TIMEOUT 180
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

    # ---- 评定文档读写（M5 验收：save→load 逐字段相等）----
    # 覆盖整份 schema：几何 + 评片表单 + 视图状态 + 像素间距 + 每条标注的定量。
    # 另有一条同样重要的不变量：输出的 JSON 必须仍是合法 labelme 文件 ——
    # 扩展字段是挂在旁边的键，不是替换。
    add_executable(tst_review_document tst_review_document.cpp)
    # ⚠️ 只链 weldcore（评定文档在 core 层，不依赖 Widgets），
    #    因此这里建的是 QGuiApplication，必须离屏。
    target_link_libraries(tst_review_document PRIVATE weldcore Qt6::Test)
    add_test(NAME review_document COMMAND tst_review_document)
    set_tests_properties(review_document PROPERTIES TIMEOUT 120
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

    # ---- 中文编码守卫 ----
    # 拦住 `QString::fromLatin1(<含中文的常量>)` —— 源文件 UTF-8 + fromLatin1
    # 会产生界面乱码，而编译与运行都不报错。这个坑已经踩过两次，其中一次
    # 还把乱码写进了数据库。纯静态检查，不需要链任何业务代码。
    add_executable(tst_encoding tst_encoding.cpp)
    target_link_libraries(tst_encoding PRIVATE Qt6::Test)
    target_compile_definitions(tst_encoding PRIVATE
        # ⚠️ 必须用 PROJECT_SOURCE_DIR（根目录），不能用
        #    CMAKE_CURRENT_SOURCE_DIR —— 在 tests/ 里它指向 tests/ 自身，
        #    于是扫到 "tests/src"（不存在），守卫测试直接空跑。
        ROOT_SRC="${PROJECT_SOURCE_DIR}/src")
    add_test(NAME encoding COMMAND tst_encoding)
    set_tests_properties(encoding PROPERTIES TIMEOUT 60
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

    # ---- 人工复核页面级测试 ----
    # 抓住「控件建了但没进布局 / 不可见」这类回归 —— 上一版的两行工具栏
    # 就是这么丢的：对象存在，编译与单测全绿，界面上什么都没有。
    add_executable(tst_review_page tst_review_page.cpp)
    target_link_libraries(tst_review_page PRIVATE weldgui Qt6::Test)
    # ---- 页面级冒烟：每一页都能打开、来回切、反复切 ----
    # ⚠️ 存在的理由：`tst_review_page` 只覆盖复核台，其余四页从来没有被
    #    任何测试打开过 —— 于是「点一下设置页就闪退」能一路活到用户手上，
    #    而它其实是个秒级可复现的栈溢出（改表格样式 → cellChanged →
    #    自己的槽 → 又改样式）。
    add_executable(tst_pages tst_pages.cpp)
    target_link_libraries(tst_pages PRIVATE weldgui Qt6::Test)
    add_test(NAME pages COMMAND tst_pages)
    set_tests_properties(pages PROPERTIES TIMEOUT 180
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

    add_test(NAME review_page COMMAND tst_review_page)
    set_tests_properties(review_page PROPERTIES TIMEOUT 180
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

    # ---- 工具系统 + 撤销栈 + 测量 ----
    # 覆盖 Prompt §5.6 的硬性要求「撤销 100 次必须回到初始状态」，
    # 以及 ToolMode 分发 / 局部 W/L / 黑度统计 / 两个对话框。
    # ⚠️ 这批断言要真开一个临时库（撤销是**写库**的），不是纯内存测试 ——
    #    只在内存里撤销的实现（撤销后关程序，数据库里的改动复活）
    #    在这一层会露馅。
    add_executable(tst_tools tst_tools.cpp)
    target_link_libraries(tst_tools PRIVATE weldgui Qt6::Test)
    add_test(NAME tools COMMAND tst_tools)
    set_tests_properties(tools PROPERTIES TIMEOUT 180
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

    # ---- 端到端冒烟 ----
    add_executable(tst_smoke tst_smoke.cpp)
    target_link_libraries(tst_smoke PRIVATE weldgui weldcore Qt6::Test)
    add_test(NAME smoke COMMAND tst_smoke)
    # ⚠️ 链接 weldgui：冒烟里有一段「人工复核叠加框与 DB 缺陷必须 1:1」的
    #    校验（ImageCanvas + DefectOverlay），那是本次合并的核心不变量。
    # 冒烟要真跑一次推理（CPU 上可能几秒），给宽裕的超时。
    set_tests_properties(smoke PROPERTIES TIMEOUT 900
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
else()
    message(WARNING "未找到 Qt6::Test，跳过单元测试构建")
endif()

# ---------------------------------------------------------------------------
# 数值对拍工具（PRD §7.4 第 3 条 / P0 里程碑）
#
# 不注册成 ctest 测试：它需要 Python 侧先导出黄金样本，
# 没样本时跑必然失败，会把 CI 弄成红灯。用法：
#     python scripts/dump_golden.py <图片...> -o gold/
#     ./build/weld_parity --gold gold/ --model models/weld_detector.onnx
# ---------------------------------------------------------------------------
add_executable(weld_parity parity_main.cpp)
target_link_libraries(weld_parity PRIVATE weldcore)
