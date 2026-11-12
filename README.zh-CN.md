# Warships 海战小样

## 启动与分享

在 Windows 游戏包根目录双击 `Warships.exe`。开局进入 40° 俯视跟随镜头，船艏朝画面左上，按 **M** 切换主视角。

分享时压缩整个 `Windows` 文件夹。收件人解压后可直接运行其中的 `Warships.exe`。如果系统提示缺少 Visual C++ 运行库，可运行包内的 `Engine\Extras\Redist\en-us\vc_redist.x64.exe`。

## 主炮、副炮与可调弹道

按 **1** 选主炮，按 **2** 选副炮。两种视角都可切换，炮组分别装填。主视角按住右键跟瞄、左键射击，俯视左键设目标、空格齐射。副炮沿用格奈森瑙 A 舰体的 15 处原版挂点、26 根炮管、横射界与禁射区，并使用原版 PMK 炮口粒子和曳光贴图。试玩设定为白色曳光，副炮装填默认 9 秒，散布比主炮大。中文快捷键可用 H 开合。

主视角瞄到敌舰时自动跟随。锁定后仍可拖动准星留出提前量，敌舰移动时准星会保持这个相对位置。按 **X** 可锁定准星附近的敌舰、切换到另一艘敌舰或解除当前锁定。

编辑工程根目录的 `NavalGameplay.json` 后重启即可生效。

| 参数 | 含义 |
|---|---|
| `projectile.muzzle_speed_meters_per_second` | 主炮初速，默认 720 米/秒，射程随弹道积分重新计算 |
| `targets.speed_knots` | 环岛靶舰航速指令，默认 30 节 |
| `dispersion.angle_degrees` | 主炮的横向散布半角，默认 0.50° |
| `dispersion.minimum_radius_meters` | 主炮近距离的最小散布半径，默认 35 米 |
| `secondary.muzzle_speed_meters_per_second` | 副炮组初速，默认 710 米/秒 |
| `secondary.reload_seconds` | 副炮组装填时间，默认 9 秒 |
| `secondary.dispersion_angle_degrees` | 副炮散布半角，默认 2.2° |

副炮采用独立高抛弹道，仰角上限 40°。瞄准解算、预测落点和实弹采用相同的弹道参数。散布随距离增长，并保留近距离的最小散布半径。旧配置缺少散布角时沿用原有散布椭圆参数。远距瞄准时，大幅向上拖动会提速，小幅移动仍用于精调。中文字体使用 UE 随附的 Droid Sans Fallback，授权随试玩包的 Docs 目录提供。

## 2026-11-12 炮击和艏浪特效

船尾加入格奈森瑙本体三处螺旋桨的六层水面白沫。转向时，艉部白沫沿真实航迹留在水面上并逐段散开。炮口新增原版灰烟和薄烟层，火焰更快收束成烟。穿甲弹用原版金属弹体和淡青曳光，弹体的远景显示比例会随相机距离调整。

炮口、穿甲弹命中、地面扬尘和落水水柱接入《战舰世界》13533378 的粒子图集及动画数据。炮口先喷出火光，再留下散开的烟。水柱从弹丸实际触碰波面的位置升起。前进时，船头会在原有泡沫上方抛出左右两束世界空间飞沫，随航速增强，停车后自然消散。

双击 `LaunchTrial.bat` 运行现有 `SourceDockTrial` 包。重新打包时，`PackageSourceDockTrial.bat` 会从 `Assets/SourceVfx` 导入炮弹并生成特效材质。取证见 `Research/SourceVfx_20261112.md`。可用 `-WakePreviousStern` 做同机位艉流对照。

## 2026-11-11 Dock 日光与舰体投影

双击工程根目录的 `LaunchTrial.bat` 启动 `Dist/SourceDockTrial/Windows`。修改根目录的 `NavalGameplay.json` 后重启生效。用 `PackageSourceDockTrial.bat` 更新同一试玩包。

Dock/Default 使用原版日光参数、双层云影和与太阳方向相符的 Dock HDR 反射探针。海水材质在波浪位移后读取 UE 方向光级联，使舰体阴影压低太阳闪光、泡沫和浪尖的直射光。阴影内保留透射、天空反射和深水吸收。格奈森瑙舰体与上层建筑按原版金属度和光泽度贴图渲染。

本机对照可用 `-NoSourceWaterShadows` 关闭几何投影，`-LegacySolarReflection` 切回上一版反射探针。诊断模式 `-SourceOpticsDebug=14` 显示水面几何可见度，`=15` 以 RGB 分别显示平面法线与太阳半向量的对齐程度、未遮挡闪光和反射几何覆盖。原版数据与对照见 `Research/DirectSun_20261111.md`。

## 2026-11-10 海面、泡沫与舰船视觉复核

Dock/Default 和 Solomon/Cloudy 默认仍使用各自原版三层 FFT 波谱；Dock 的 150/25/7 米波段和已核实的原始谱参数没有改写。本轮把 Dock/Solomon 的波动时间倍率降为 0.70，以减轻近景高频“果冻”运动；共享的连续大尺度坐标扰动缓解周期性重复，远景网格位移按顶点间距选择 FFT mip，近船区域仍保留完整位移和浮力一致性。`-OceanMotionScale=`、`-OceanMacroWarp=0..1`、`-OceanVertexFilter=0..1` 可分别对照。完整旋转第二方向波谱已实现为 `-OceanCrossSea=0..1`，但实拍发现当前视角下默认交叉会加重远景条纹，因此默认仍为原版方向谱 `0`。独立的低强度交叉坡度只影响水面法线，`-OceanCrossSlope=` 可对照。

泡沫继续由源三层历史量、Jacobian 波峰和 Low/High RG 纹理控制，环境光使用原游戏 build 13533378 提取的七组 SH 向量，来源见 `Config/SourceFoamSH.json`。舰尾第 6 层泡沫印章宽度调为 0.70、覆盖率调为 0.65，使尾迹从大面积浅色膜分出断续纹理；`-WakeLegacySternFoam` 可回退。修正 UE 已带灯色的太阳照度在泡沫分支被再次乘色的问题，并保持直射亮度；`-FoamLegacySunTint` 可对照旧颜色。

Dock 的场景太阳使用斜向 320°／35°，天空填光增强以显出舰船阴影侧细节；水体补回源着色器中的浪尖次表面受光，并对近距离暗部加入受控透射。源天空探针、坡度矩 Fresnel 与 Beckmann 日光闪烁仍参与反射。额外的远景 Fresnel 平均和三点探针角向积分经 A/B 发现会压暗海面、加重横纹，因此默认关闭，可用 `-OceanFarFresnelIntegration=`、`-OceanAngularLobe=` 单独复核。`-SourceOpticsDebug=1..9` 提供各光学项诊断。原版水下预渲染颜色尚未移植，深水暗部仍使用明确的 UE 适配值。

格奈森瑙 72 个材质按原纹理重建钢材与木甲板的金属度、粗糙度；打包前会自动刷新材质。默认抗锯齿改为 TSR（`r.AntiAliasingMethod=4`）、120% 渲染比例，关闭运动模糊。此前 FXAA 确实开启，但对接近单像素宽的桅杆和缆线不足；TSR 的高质量历史采样使其更稳定。关闭 0.15 锐化的实拍会损失船体和海浪细节，因此保留。独立试玩包用 `PackageSourceDockTrial.bat` 重建，脚本在工程内使用 `Saved/LocalDDC`，并刷新海水与舰船生成资产。当前包位于 `Dist/SourceDockTrial/Windows`，下文为历史版本记录。

## 2026-11-09 细波、天空反射与舰船光照

默认 Dock 海面在原三层 FFT 的最短波坡度上增加一层仅影响水面法线与反射的细纹：空间频率默认 2 倍、强度 0.35。大浪位移、浮力和泡沫历史仍由原三层 FFT 决定，因此船的颠簸与尾流不会因视觉细纹加速。可用 `-RippleStrength=0` 对照关闭，用 `-RippleStrength=0..1`、`-RippleFrequency=1..3` 调整；远景仍按像素足迹过滤细节。

场景启动后采集当前天空盒，海面在原版预滤波反射上叠加天空低频色彩变化；舰船的天空光照也来自当前场景。改变天空或天气后可调用 `ASeaEnvironment::RefreshSkyLighting()` 重新采集。使用原版反射作为基底，是为了保留其太阳亮斑的预滤波形状，避免 UE 立方体自动 mip 在水面形成过亮的银色长条。

默认关闭 Lumen 全局光照和 Lumen 反射，海面采用独立屏幕空间反射；关闭 TAA。2026-11-10 版本进一步改用 FXAA。原场景的太阳方向与级联阴影仍沿用 Dock 参数。此为当前场景下的视觉适配，舰船自身涂装与参考战舰不同，不能只凭明暗视为同一材质。试玩包由 `PackageSourceDockTrial.bat` 重新生成，所有大体积资产与测试截图留在本机。

## 2026-11-09 原版海面对照

默认海水从 Dock/Default 原版参数生成三层 FFT 波场，保留原版泡沫历史、Jacobian 波帽门限和受光合成；`-WaterPreset=Solomon` 可切换到 Solomon/Cloudy。修正了 HDR 天空立方体采样轴，使太阳方向与原版亮区对齐；源模式使用原版 Beckmann 日光闪烁、坡度矩菲涅尔和反射 mip 选择，并让 UE 水体吸收与散射的总衰减保持原版系数。`-SourceOpticsDebug=1/2/3/4/5` 分别查看太阳照度、最终闪烁、未乘菲涅尔的闪烁、天空反射和闪烁分布，正常游玩不需设置。

当前只是原版公式与资产在 UE 场景中的对照移植：平面反射、折射、浑浊散射和次表面光仍有引擎适配，高俯视镜头的亮带与开阔海面白帽尚未达到参考图效果。试玩包保留本机，不随核心代码提交大体积资源与测试截图。

## 当前版本：相机与海面

进入俯视模式会跟随本舰。按 G 回舰并恢复跟随。按住 G 时用 WASD 或屏幕边缘平移，可在跟随中调整相对偏移。松开 G 后，相对偏移保留，下一次平移会切换为固定世界位置的自由镜头。Q/E 转动相机，滚轮缩放，Shift+滚轮调整俯角。右键海面下达航向，F/V 调整车钟，左键选火炮目标，空格齐射。

M 切换主视角。W/S 调车钟，A/D 打舵。按住右键跟瞄，点按左 Shift 切换持续瞄准镜，B 单独切换望远镜，左键开炮。进入瞄准时保留准星所指的落点，镜头按落点距离调整高度和俯仰。小地图在俯视模式画实际视口投影，在主视角从本舰画视野扇形，瞄准时随视场收窄。刻度上方的 A、B、C 圆圈跟随各主炮塔的实际方向，并显示装填进度。

远距离瞄准会渐进抬高镜头，并自动减小鼠标竖向输入引起的射程变化。水面照准用平均海平面，岛礁与舰船仍按实际碰撞面取瞄点。开局主炮停在初始方位，选择目标后开始转动。

左侧 Demo 快捷键面板按 H 展开或收起，俯视时也可点击面板标题。小地图显示 12 × 12 公里的场景范围。玩家在岛西南约 4.3 公里处出生，除固定靶舰外，还有三艘沿不同半径绕岛的目标舰。

直接编辑工程根目录的 `NavalGameplay.json` 可调整最大航速（节）、主炮装填时间（秒）、炮塔转速（度/秒）和三个散布半径（米）。横向、纵向半径对应最大射程；实际散布半径从最小值随距离线性增加。保存后重启游戏生效。独立包中的同名文件放在 `Warships.exe` 旁边；无效或越界数值会忽略并沿用船只资产默认值。

海面使用更明显、较慢的长浪与较弱的细浪；近景水色加入与预设浑浊度关联的水体散射，泡沫覆盖降低且纹理位置经大尺度扰动。远景雾的上限和细节衰减已调低；最大俯视距离用同一 FFT 的历史场保留轻微浪区明暗，`-FarGroupGain=` 可在 0 至 2 之间调节，默认 0.5。以下旧版本段落记录历史修改；操作以本节为准。

## 2026-11-08 火炮与俯视操作修正

俯视模式按住 Q/E 绕舰旋转镜头，不改变舰船舵位；右键航向指令、F/V 车钟和 M 模式切换保持可用。

炮塔按目标方向预估炮口位置解算，减少炮口随炮塔转动造成的反复追逐；READY 判定加入小范围容差和滞回，以减少随浪摇动时的状态闪动。远距点击会给舰首、舰尾炮口留出射程余量。空格下达一次逐炮齐射指令，转动中或装填中的炮会等待就绪再开火；重新点击目标或切换操作模式会取消未发射的指令。界面明确区分 `RANGE`（距离/仰角不可解）、`ARC`（射界外）、`TURN`（转动中）、装填倒计时与 `READY`；`READY LAND` 表示当前弹道先命中地形，但火炮仍可发射。

## 2026-11-08 画面与火炮操控更新

俯视模式下，每座主炮在近处海面显示一条随实际炮管转动的半透明方向线；线段逐渐消隐。原有目标十字与弹着括号仍分别表示指令目标和按当前炮管方向积分得到的首个碰撞点。炮塔水平与俯仰响应统一乘以可调的 `TurretResponseMultiplier=1.8`，独立于船体转向速度。

远景炮弹增加小型屏幕拖尾标记，同时缩短原本过长的 3D 发光拖尾；这些改动只影响可见性，不改变弹道、命中盒或伤害。海面细坡度在战术视距保留得更远，远处的粗糙度增长放缓；导数采样仍过滤低于像素的细节。工程以 100% 渲染分辨率、16 倍各向异性过滤、适度锐化和关闭运动模糊为默认画质配置；`LaunchTrial.bat` 默认以 1920×1080 打开最新版。`PackageTacticalTrial.bat` 会先从源码刷新海面材质，再构建独立包。

## 双操作模式（本次源码更新）

现在默认进入俯视战术模式，M 在俯视战术与跟舰瞄准模式之间切换。俯视相机默认向下 40°；WASD 和屏幕边缘平移视角，G 回舰，Q/E 绕舰旋转视角，滚轮改变远近（最大距离 650000 UE cm），Shift+滚轮调整俯角。右键海面下达直线航向指令，船体按实际舵速和惯性转向；F/V 改变车钟挡位。接近目的地时自动下达停车挡；当前不做绕岛寻路，岛礁碰撞仍由原运动组件处理。

俯视模式左键点击海面或敌舰设定固定世界坐标的火炮目标，空格下达逐炮待命齐射。引导 UI 分别显示航行目标、火炮目标、各炮塔当前弹着点、射界/转动/装填与弹道解算状态。炮塔预测弹着点显示为编号圆圈，外环颜色按装填进度补齐；目标周围的椭圆表示弹着散布范围，随射程增大。炮弹各自随机落在该范围内，移动敌舰仍需手动取提前量。M 切换回跟舰模式后，W/S、A/D、鼠标视角、左键射击可用；右键按住期间主炮随镜头转向，左 Shift 点按切换持续瞄准和水平瞄准镜。两种模式共用 `HandlingResponseScale=1.5`，提高车钟、舵机、横向响应和转向速度；这是可调的节奏适配，不是从参考游戏恢复出的内部物理系数。

新试玩包使用 `PackageTacticalTrial.bat` 构建到 `Dist/TacticalTrial/Windows`；启动器优先选择该包。原 `Dist/FineWaterTrial` 独立包保留用于对照。下文 FineWater 验证记录对应旧版。

UE 5.7.1，入口地图 `/Game/Maps/Archipelago`。双击 `LaunchTrial.bat` 优先启动最新的 TacticalTrial 独立版，也可打开 `Warships.uproject` 后运行地图。海面、岛礁及敌舰在运行时生成。`PackageTacticalTrial.bat` 编译并打包当前工程至 `Dist/TacticalTrial`；`PackageTrial.bat` 是旧海水资产重建入口。

当前海面对照版入口为 `Dist/SourceDockTrial/Windows/Warships.exe`。复制试玩包时需要保留整个 `Windows` 文件夹。`LaunchTrial.bat` 优先选择 SourceDockTrial；该包不存在时回退到 TacticalTrial 等旧版，最后使用编辑器启动。使用 `PackageSourceDockTrial.bat` 重建并打包当前海面对照版；此前版本保留在各自目录中。

默认海水使用原版 Dock/Default 预设的 150/25/7 m 三层 FFT 波段，并启用源公式对照模式；`-WaterPreset=Dock` 和 `-WaterPreset=DockSource` 与默认相同。`-WaterPreset=Solomon` 使用所罗门群岛 Cloudy 波谱；`-WaterPreset=Harbor` 切回此前的外观适配版，其 FFT 域为 431/47/7 m、时间倍率为 0.72。各预设共用 Demo 地图，泡沫和反射材质按模式切换。原版参数证据见 `Research/ocean_v4/PORT.zh-CN.md`。源模式仍有 UE 反射、透射和曝光适配，不能视为原版逐像素复刻。

新版海面白沫由三层 FFT 的持续泡沫历史驱动分布和生灭，并按密度显露连续纹理中的薄膜、孔洞、分叉细丝与微泡。细、宽两层先独立显露，再按覆盖率合并；配对法线、粗糙度和反射同步变化。细网与法线选自用户提供的 SimulatedWater 资产，来源记录位于 `Assets/FoamDensity/provenance.json`。着色代码位于 `Tools/foam_density.hlsl`，本轮完整重建入口为 UE Python `Tools/prepare_detail_water.py`，其中会调用原密度泡沫重建流程。前版密度实现边界和参数见 `Research/FoamInvestigation_20261105/DENSITY_FOAM.zh-CN.txt`。

细浪改为独立的坡度矩纹理：移除原先旋转、放大重采样 `Grad2` 的克隆层，加入 23 m 四相位和 7.9 m 双相位的细纹理运动。纹理保存坡度及其平方，mip 平均后可估计未解析细节的方差，再接入现有反射；跨相位方差采用独立近似。这层增加着色褶皱，船体起伏仍由 FFT 波面驱动。代码位于 `Tools/water_slope_detail.hlsl`，来源及烘焙记录位于 `Assets/WaterDetail/detail_moments_provenance.json`。

原法线取自用户的 SimulatedWater `Water_3_Normal_Tex`，与 WaterStamp 15 号的源图相同。UE 导出的 PNG 尚未应用源资产的绿色通道翻转，因此烘焙坡度时翻转一次，减去全图平均坡度后保存为线性 RGBA16F；导入后的坡度矩纹理保持线性。泡沫细层及配对法线的采样梯度缩至 0.7 倍，约相当于轻调低 0.51 级 mip，保留多级过滤以改善近处薄膜和细丝的清晰度。

尾流将 `IntensityChannels[5]`（索引 5）的默认值由 1 修正为原成对曲线的共同中性点 5，消除持续偏向一侧的尺寸和寿命调制。对源资产标记 `velocityOriented` 的层，纹理出生方向改按实际二维速度对齐，发射锚点仍随船体；这是 UE 方向适配，原生 CPU 的完整方向写入过程尚未恢复。`-WakeDiagnostics` 输出航向、速度方向和左右粒子数量；`-WakeLegacyOrientation` 单独回到旧船体朝向，`-WakeLegacyIntensity` 单独恢复旧通道值，便于对照。

本轮完整说明及实际验证记录位于 `Research/FineWater_20261105/FINE_WATER.zh-CN.txt`，打包时复制为 `Docs/FINE_WATER.zh-CN.txt`。下面保留的历史验证记录属于各自版本；FineWaterTrial 的构建、实跑和截图结论以该报告为准。

可在启动器后附加 `-FoamDebug=1/2/3/4/5` 查看历史量、标定密度、最终覆盖率、坡度和远景因子。当前 Dock、Solomon 源模式默认 `-FoamStyle=0`，Harbor 外观适配版默认 `-FoamStyle=1`；可显式切换对照。`-NavalVisualTest -FoamEvolutionTest` 在固定相机下输出24张连续变化截图。Harbor 模式下，参数 `FoamLow/High/Gain` 控制密度映射，`FoamTile` 以厘米控制细节周期，`FoamStrength/Normal` 控制白沫与微表面强度。

## 旧版操作记录（以文首当前版本为准）

本轮还根据实际尾流快照标定 `StreamVelocityAdapter=.25`，将旧移植中约130米的舰首侧向漂移收至约35米。`-WakeStreamScale=` 可单独标定，`-WakeLegacyDrift` 可查看旧漂移。这是UE尺度适配，原版速度单位仍未完整闭合。

| 操作 | 按键 |
| --- | --- |
| 车钟升一挡 / 降一挡 | W / S |
| 倒车、停车、1/4、1/2、3/4、全速 | 连按 W / S 切换 |
| 左右舵，松开回中 | A / D |
| 五档固定舵位 | Q / E |
| 观察与瞄准 | 鼠标 |
| 点按进入或退出持续瞄准镜 / 单独切换望远镜 | 左 Shift / B |
| 锁定准星附近敌舰 | X |
| 单炮塔 / 剩余炮塔齐射 / 持续轮射 | 左键单击 / 双击 / 按住 |
| 按住让主炮随镜头转向 | 鼠标右键 |
| 航行镜头距离 / 望远镜 2、3.5、6、12 倍 | 滚轮 |
| 舰桥视角 | V |
| 重置 / 退出 | R / Esc |

出生点在岛屿西南的外海，固定靶舰和三艘环岛目标都以红色标记显示。舰体转到侧舷对敌，才能让三座主炮都进入射界。HUD 显示实际航速、车钟、舵位、装填、炮塔跟随、飞行时间、命中数字和小地图。炮塔显示 ARC 时目标超出射界，TURN 表示正在旋转，READY 表示可以开火。

跟舰航行视角初始约 40° 俯视。按住右键或点按左 Shift 会以准星当前所指的位置进入瞄准，镜头随落点距离调整抬升和俯仰。按 X 可锁定准星附近的敌舰。近距离会受主炮最低俯角限制，抬高准星可选择更远的海面。首次对准侧舷需要等待炮塔转向。

## C++ 扩展位置

- `UShipDefinition` 数据资产 `/Game/Naval/DA_Gneisenau` 配置舰船、三个炮塔挂点、船体运动和弹道参数。新增舰型可创建另一份数据资产。
- `UShipMotionComponent` 负责固定步长航行、六档车钟、五档固定舵位、转弯减速、横向响应、四点波浪采样与碰撞。
- `UShipFireControlComponent` 负责每座炮塔射界、转速、俯仰、装填与炮口弹道解算。`ANavalProjectile` 用同一积分器推进，并逐段检测舰体、岛礁和海面。
- `UShipDamageComponent` 负责伤害、进水、倾覆和沉没。当前装甲模型为按入射角缩放的简化模型。
- `ANavalPlayerController` 负责相机和瞄准输入。`ANavalTrialHUD` 读取组件状态绘制界面。
- `ASeaEnvironment` 提供共享波面高度与场景。`USpectralOceanComponent` 生成方向波谱，`OceanFFT` 运行三层 256×256 GPU 逆 FFT；`UOceanSpectrumProfile` 数据资产配置风速、波长、风区、泡沫和随机种子。
- `UNavalWakeComponent` 记录航行路径，向海面材质传递尾流历史；泡沫直接合成在同一海面上，避免两层位移网格相交产生黑洞。保留网格尾流作为可选实现。`ASeaFeedback` 管理炮口、飞溅、撞击和空间音频。

## 来源与实现边界

格奈森瑙船体、主炮及纹理来自本机《战舰世界》build 13533378。原始 GLB 已拆为船体、三座炮塔和三组双联炮管。Ocean 地图的平面和泡沫纹理保留来源记录。见 `Research/asset-evidence.json` 和 `Research` 中的参数子集。

此前重建了船模的无效自定义法线、镜像后的面朝向和硬边，并为金属、镂空网格、玻璃分别配置材质。法线修复后的 FBX 回读结果见 `Research/ship-blender-normal-audit.json`。

海面已改为 JONSWAP/TMA 方向波谱、三层 256×256 逆 FFT、水平位移、Jacobian 泡沫历史及带 mip 的法线场。核心公式来自本机海水 DXBC 的反汇编复核，证据见 `Research/ocean_v2/findings.json`。这是在 UE5 RDG/Compute Shader 上重写的实现；原 DX11 二进制不能直接充当 UE 材质。光学使用 UE Single Layer Water，保留原版泡沫纹理。

原版 native 上传的风速、fetch、patch/UV 和时间换算尚未全部恢复，Harbor 当前的 431/47/7 m 波层及风浪强度属于明确可调的适配。没有把这些参数声称为已核实的原版世界尺度。尾流为基于船体路径的 UE 实现，未完整移植原版局部流体求解器、反射和粒子系统。中央岛礁、基础火花/烟雾/水花和声音样本为本次制作，声音仍可替换为录制素材。

航行响应根据客户端参数和已核实的公开规则实现，部分响应曲线为小样拟合。弹道采用恒定空气密度的二次阻力模型，保留可调时间倍率。炮塔逐座解算，炮弹与预瞄共用积分器。

目标锁定按本地恢复的 `ClientTargeting` 与 `AimAssist` 控制流实现。先预测目标距离，再沿玩家瞄准射线放置目标点，保留横向提前量操作，并处理舰体深度、目标高度和水面回落。代码中的基础相机落点、动态波面、目标边界与原版单位换算仍有适配。详细字节码位置、SHA256和限制见 `Research/AIMING_CONTROL_FLOW.md`。

本机工程保留提取资源的来源标识。对外发行时需为第三方模型、贴图取得适用授权或替换资源。

## 构建与自检

运行 `PackageTrial.bat` 会先编译 `WarshipsEditor Win64 Development`，再通过 UE Python commandlet 执行 `Tools/prepare_detail_water.py`，随后生成 `Dist/FineWaterTrial` 的 Windows Development 包并复制说明文件。手工重建也应使用此完整入口；它会导入 `Assets/WaterDetail/T_WaterDetailMoments.dds`、重建 Harbor 波谱，再调用密度泡沫材质流程。先备份 `Content/Naval`，因为重建会覆盖同名生成资产。旧 `prepare_iteration2.py`、`prepare_density_water.py` 和 `build_assets.py` 仍保留，但单独运行它们不包含本轮完整流程。

`-NavalSmokeTest` 运行推进、转向、炮塔跟随、命中与沉没的端到端自检。自检使用临时舰船配置加快装填，结果写入运行日志的 `NAVAL_SMOKE_PASS` 或 `NAVAL_SMOKE_FAIL`。

`-OceanFFTValidate` 读取 GPU 波场，与相同初始谱的完整 CPU 直接傅里叶求和对照，检查高度、水平位移及虚部残差。`-NavalVisualTest` 自动截图船体、尾流和海面；`-NavalInputTest` 通过真实 InputKey 路径运行输入检查。配合 `-RenderOffscreen -Unattended` 可无可见窗口运行。

2026-11-04 第二轮验证：7 个船体部件通过 UE 材质槽、导入法线和 Mikk 切线检查；编辑器 C++ 构建与海面材质生成通过。`Saved/SpectralVisualFinal.log` 记录三张 1600×900 实际截图和 GPU 对照：最大高度误差 0.000631 m、水平位移误差 0.001783 m、虚部残差在日志精度下为 0。截图为 `Saved/NavalHullFixed.png`、`NavalWakeFFT.png`、`NavalOceanFFT.png`。

`Saved/SpectralCombat.log` 记录 `NAVAL_SMOKE_PASS speed=0.00 hits=4 damage=10000 sinking=1`。自检先验证推进和转向，再停车射击，因此结束速度为 0；临时配置使用靶舰 10000 生命值、0.5 秒装填，普通试玩仍为 30000 生命值、26 秒装填。

`Saved/SpectralInput.log` 中 41 项真实输入检查全部通过：六档车钟与限幅、固定舵、四档实际 FOV、滚轮、开关镜、单次鼠标光学缩放、RMB 保持与释放，以及开火状态传递。测试中己舰移动 200 m 后，释放首帧瞄准点漂移为 0，稳定后距离辅助重算变化约 12.45 cm。开火输入检查不代替命中检查；后者由上述战斗自检覆盖。

离线控制模型覆盖帧率一致性、24 kn 满舵稳态、415 世界米转弯半径、倒车与停止；四档倍率、2000 组相机几何及短按缓冲边界也通过。新版弹道与独立 RK4 在所测案例中最大水平偏差约 0.765 地图米（0.383 世界米），这些结果衡量实现一致性，不证明完全等同于原版。详细边界见工程 `Research/handling/FEEL_REFINEMENT.md` 和包内 `Docs`。

第二轮独立包也完成相同回归：`Saved/SpectralPackagedInput.log` 的 41 项输入检查通过；`Saved/SpectralPackagedCombat.log` 记录 4 次命中、10000 伤害和沉没；由根目录启动器运行的 `Saved/SpectralPackagedVisual.log` 通过三组实际画面与 GPU 校验，最大高度误差 0.000935 m、水平位移误差 0.002656 m。第二轮截图保存在 `Dist/SpectralTrial/Windows/Warships/Saved`。这些数值衡量 GPU 与同源 CPU 波谱的一致性，不衡量与原版画面的相似程度。

第二轮二进制、6 张截图和 9 组构建/运行日志的 SHA-256 及通过标记保存在 `Research/iteration2-validation.json`。

上一版晴天海面已通过 Windows 打包和独立 EXE 的 `-NavalVisualTest -OceanFFTValidate`。本机记录为 `Saved/ClearWaterPackage.log` 和 `Saved/ClearWaterPackaged.log`。

原版海面移植版已通过 Windows 打包与独立 EXE 实跑。使用 `-NavalVisualTest -OceanFFTValidate -OceanLocalValidate` 验证局部波场、全局 FFT 和三组实际画面。日志位于 `Saved/SourceWaterPackage.log` 与 `Saved/SourceWaterPackaged.log`，画面位于 `Dist/SourceWaterTrial/Windows/Warships/Saved`。

当前验证覆盖固定时长的功能、输入、渲染与数值回归，尚未进行长时间稳定性测试。多人同步、完整装甲分区、复杂天气与 AI 作战留待后续扩展。
