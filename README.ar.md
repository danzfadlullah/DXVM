# DXVM

**من DirectX إلى Vulkan على Mali.** ICD من نوع Vulkan-on-Vulkan يجعل DXVK يعمل على معالجات Mali، مخصص لـ Winlator و Bannerlator.

[![Release](https://img.shields.io/github/v/release/danzfadlullah/DXVM?label=release)](https://github.com/danzfadlullah/DXVM/releases)
[![License](https://img.shields.io/github/license/danzfadlullah/DXVM?label=license)](LICENSE)
[![Platform](https://img.shields.io/badge/platform-Android%20arm64-555)](docs/device-probe.txt)
[![DXVK](https://img.shields.io/badge/DXVK-3.1.1-478AD6)](https://github.com/doitsujin/dxvk)

[English](README.md) · [Bahasa Indonesia](README.id.md) · [中文](README.zh.md) · **العربية** · [Русский](README.ru.md) · [हिन्दी](README.hi.md)

[ما هو](#ما-هو) · [الحالة](#الحالة) · [البدء السريع](#البدء-السريع) · [الدعم](#الدعم) · [ما يغطيه](#ما-يغطيه) · [القيود المعروفة](#القيود-المعروفة)

## ما هو

يقع DXVM بين DXVK وبرنامج تشغيل Mali الحقيقي. يغطي ميزات Vulkan التي لا يوفرها Mali، مثل القوام المضغوط بالكتل (block-compressed textures)، وclip وcull distance، وdual-source blend، وmulti-viewport، ثم يمرر الباقي إلى برنامج التشغيل. يعرض عبر Mesa X11 WSI (برمجي افتراضيًا؛ وAHardwareBuffer الأصلي اختياري عبر `DXVM_WSI_AHB=1`).

DXVM ليس Vulkan layer. يراه loader بوصفه ICD، ويمرر DXVM العمل إلى برنامج التشغيل الحقيقي.

![تُترجم استدعاءات D3D9 أو D3D11 أو D3D12 أو OpenGL من لعبة Windows إلى Vulkan، وتمر عبر DXVM ICD، ثم تصل إلى مشغل Mali أو PanVK](docs/architecture-final.svg)

## الحالة

`v0.6.1` هو الإصدار الحالي (خط دعم DXVK 2.x/3.x).

- **كائنات مزامنة أصلية (v0.5.20).** أصبح `VkSemaphore` و`VkFence` كائنين من Mesa يملكهما DXVM وتدعم مزامنتهما الدائمة سيمافورًا أو fence سفليًا (المرحلة 1 من `docs/architecture-native-driver.md`). يرفق Mesa WSI المؤقّت الخاص به بكائنات DXVM نفسها، فيُشار إلى سيمافور الاكتساب أصليًا وتختفي الإشارة اليدوية. يحوّل تحويل الإرسال المقابض السفلية ويُسقط الانتظارات على مؤقتات WSI التي تعني «تمت الإشارة بالفعل». تم التحقق على PanVK ‏(DX9 32/0، DX11 69/3) وعلى Mali blob دون انحدارات لكل حالة مقابل خط أساس v0.5.15.
- **دعم المشغل الخارجي (PanVK) ما يزال تجريبيًا (v0.5.20).** مع PanVK كمشغل سفلي يصل DXVM الآن إلى نتائج الأساس الأصلية (BCnBench DX9 32/0 وDX11 69/3 وDX12 93/1)، لكن المسار يبقى تجريبيًا: تعتمد نسج BC وإنشاء خطوط الأنابيب على مسارات PanVK الأصلية عبر المرور المباشر في DXVM (تبقى تمريرات تظليل Mali الخاصة وتفريغ الواصفات وحارس خط DX9 محصورة بالمشغلات التي تحتاجها)، وتُصفى إعلانات الامتدادات لمجموعة Android المسموحة في وقت التشغيل حتى تقبل المشغلات السفلية Mesa الصارمة إنشاء الجهاز، ويُرسل سيمافور اكتساب WSI أصليًا عبر كائنات مزامنة يملكها DXVM. توقع حواف خشنة في مسارات PanVK الخاصة (مثل بطء التجميع البارد الأول داخل العملية)؛ يبقى Mali blob الهدف الرئيسي المتحقق منه.
- **تم إصلاح مسار pure القديم (v0.5.18).** يعالج مسار BCn ‏`pure` (فك CPU إلى RGBA8) الآن BC6H/BC7 والأحجام الفردية ورفع ثلاثي الأبعاد بشكل صحيح؛ وتصل عروض BC7 sRGB إلى تنسيق sRGB. تبقى غرائب خاصة بـ pure: حالات `lifecycle`/`image_to_image` تفشل.
- **محدد مسار BCn (v0.5.17).** `DXVM_BCN_PATH=full|pure` يختار مسار المحاكاة (الافتراضي `full`). الأسماء القديمة `DXVM_BCN_LEGACY=1` (=pure) و`DXVM_NO_ARRAY_RGBA=1` (=full) ما تزال تعمل.
- **تُوجّه نسيج BCn المصفوفي/ثلاثي الأبعاد إلى RGBA8 افتراضيًا (v0.5.16).** تعيد قراءات العيّنات لصور ASTC المصفوفية صفرًا على Mali blob، ويبقى سحب SRV لكل طبقة لمصفوفات BC أسود في كل شكل؛ لذلك تُفكّ نسيج BC المصفوفي/ثلاثي الأبعاد الآن إلى صور RGBA8 (مفتاح الإلغاء `DXVM_NO_ARRAY_RGBA=1`). سحب SRV للمصفوفة الكاملة موثّق ويعمل صحيحًا؛ وتبقى نسيج BCn ثنائي الأبعاد على تحويل ASTC الكامل.
- **DX9 لم يعد ينهار عند خطوط أنابيب FFP/التكرار (v0.5.15).** تجعل خطوط أنابيب DXVK-D3D9 ذات الوظائف الثابتة مع العديد من السمات الوهمية على ربط معدل النسخ مترجم Mali ينهار؛ يرفض الغلاف الآن هذه البصمة الدقيقة بأمان (مفتاح الإلغاء `DXVM_NO_DX9_PIPE_GUARD=1`)، لذا تكتمل مجموعة DX9 مع فشل تلك الحالات بدل موت العملية. لا يتأثر DX11/DX12.
- **DXVK 3.1.1 يعمل على Mali.** ألعاب D3D11 وD3D9 تبدأ وتعرض وتُقدَّم. تم التحقق بواسطة [BCnBench](https://github.com/danzfadlullah/BCnBench) x64 (DX11 وDX9) وNeed for Speed Most Wanted Black Edition (D3D9).
- **أصبحت نسيجات BCn تُعايَن بشكل صحيح على Mali (v0.5.14).** تم التحقق من معاينة BC إلى ASTC من البداية إلى النهاية باستخدام BCnBench DX11 ‏(BC1/2/3/4/6H/7). الإصلاح: يعيد الغلاف إصدار واصفات uniform-buffer المتتبعة فورًا قبل ربط الرسوميات، لتعويض لقطة واصفات برنامج تشغيل Mali عند الربط.
- **دعم BCn يُبلَّغ عبر `vkGetPhysicalDeviceFormatProperties2`**، وهو المكان الذي يسأل فيه DXVK 2.x/3.x عن دعم الضغط بالكتل.
- **يتم الحفاظ على views sRGB لـ BCn.** يفعّل D3D9 وضع sRGB عبر sampler state على resource من نوع UNORM. أصبحت إعادة كتابة ASTC تحتفظ بصيغتي view من نوع UNORM وsRGB وتترجم الـ view المطلوب، فتعود عملية فك ترميز sRGB صحيحة.
- **يتم محاكاة استعلامات تخطيط maintenance5.** يفتقر Mali blob إلى `vkGetDeviceImageSubresourceLayoutKHR` الذي يستدعيه DXVK 3.x دون فحص NULL لخرائط DIRECT؛ أصبح الـ wrapper يجيب الآن من صورة مؤقتة. أصلح هذا تعطل لعبة Naruto Storm 3 (DX11). كما يتم تجريد حزمة الإصدار وبناؤها بـ `-Os` (نحو 4.9 MB).
- **يعمل Direct3D 12 عبر vkd3d-proton.** نجح إنشاء جهاز FL 12.1 على Mali: يقدّم الـ wrapper السطح الذي يتطلبه vkd3d-proton بشدة (مقسّم سمات الرأس، وpush descriptor، وفهرسة الواصفات بحدود 1M) ويحاكي push descriptor. تم التحقق بواسطة حزمة DX12 في BCnBench؛ تظل تظليلات الشبكة وتتبع الأشعة غير مدعومة على وحدة المعالجة هذه.
- **هل تريد التحقق بنفسك؟** احصل على [BCnBench](https://github.com/danzfadlullah/BCnBench)، وهو اختبار قياس نسيج BCn المستخدم لفحوص DX9/DX11 أعلاه.
- **`VK_KHR_present_wait` معطّل افتراضيًا** لأن blob الخاص بـ Mali يفشل في `vkWaitForPresentKHR`. اضبط `NO_PRESENT_WAIT=0` لإعادة تفعيله.
- **إصلاح جانب stencil في `vkCmdPipelineBarrier2`**، مع تمرير أوسع لـ maintenance5/6 الذي يحتاجه DXVK 2.x/3.x.
- **تتم قراءة تحميلات BCn عبر خريطة التطبيق نفسه**، ولا تُدمَّر مخازن staging إلا بعد تصريف قائمة الانتظار. أزال ذلك تلف النسيج المتقطع تحت DXVK 3.1.1.
- مسار DXVK 1.10.3 الذي تم التحقق منه ما زال يعمل.

### مسارات محاكاة BCn

يحاكي DXVM نسج BCn على Mali، الذي لا يدعم BC، بتحويلها عند الرفع. يختار `DXVM_BCN_PATH` الاستراتيجية (الافتراضي `full`)؛ ما تزال الأسماء المستعارة القديمة `DXVM_BCN_LEGACY=1` (= `pure`) و`DXVM_NO_ARRAY_RGBA=1` (= `full`) تعمل:

| المسار | كيف يعمل | الفوائد | العيوب |
|---|---|---|---|
| `full` (الافتراضي) | يُحوَّل كل نسيج BCn إلى ASTC 4x4 عند الرفع (BC6H إلى ASTC HDR). | أقل ذاكرة (16 بايت لكل كتلة 4x4، مثل BCn)؛ سرعة سحب ASTC الأصلية؛ سحب SRV للمصفوفة الكاملة يعمل. | سحب SRV لكل طبقة لمصفوفات BC وسحب الحجم ثلاثي الأبعاد يعيدان أسود/قمامة على Mali blob (انظر القيود المعروفة). |
| `pure` | يُفكّ كل نسيج BCn إلى RGBA8 على CPU (RGBA16F لـ BC6H)؛ بلا ASTC في أي مكان. | فك دقيق بلا خسارة تحويل (يختفي عيب حافة BC5)؛ يعمل حيث لا يتوفر مسار ASTC. | أعلى ذاكرة (64 بايت لكل كتلة 4x4، و128 لـ BC6H)؛ تبقى غرائب المسار القديم (حالات `lifecycle`/`image_to_image` تفشل). |

الجهاز الذي تم التحقق عليه: Mali-G615 MC2 (`vendorID 0x13b5`، `deviceID 0xb8a31030`)، برنامج التشغيل `v1.r44p1-01eac0...`، Vulkan 1.3.247 عبر WineVulkan. يرى DXVK وHUD الجهاز باسم `DXVM(Mali-G615 MC2) 0.6.1`.

*تم التحقق من DXVM حاليًا على الجهاز أعلاه فقط. قد تختلف النتائج على وحدات معالجة Mali الأخرى أو إصدارات برامج تشغيل أخرى ويجب اعتبارها تجريبية؛ يرجى الإبلاغ عما تلاحظه.*

## البدء السريع

1. نزّل `dxvm-v0.6.1.tzst` من [Releases](https://github.com/danzfadlullah/DXVM/releases).
2. استورده عبر Wrapper Manager داخل التطبيق، أو فك ضغط `usr/` إلى جذر imagefs للحاوية.
3. اختر **DXVM** كـ Vulkan wrapper للحاوية أو اللعبة.

<details>
<summary>محتويات الحزمة</summary>

```text
usr/lib/libvulkan_wrapper.so
usr/lib/libdxvm_wsi_layer.so        # غير فعّال؛ لا حاجة لمتغيرات layer
usr/lib/libadrenotools.so
usr/lib/lib{file_redirect_hook,hook_impl,main_hook,gsl_alloc_hook}.so
usr/lib/libc++_shared.so
usr/share/vulkan/icd.d/wrapper_icd.aarch64.json
usr/share/vulkan/explicit_layer.d/VkLayer_DXVM_WSI.json
```

</details>

## الدعم

| DXVK | D3D9 | D3D11 | D3D12 |
|---|---|---|---|
| 3.1.1 | تم التحقق | تم التحقق | تم التحقق (vkd3d) |
| 1.10.3 | تم التحقق | تم التحقق | غير مدعوم |

تم التحقق من DXVK 3.1.1 بواسطة [BCnBench](https://github.com/danzfadlullah/BCnBench) x64 وNFS Most Wanted. يبقى DXVK 1.10.3 على مساره الذي تم التحقق منه.

## ما يغطيه

| المجال | الاستراتيجية |
|---|---|
| BC1 حتى BC7 | تحويل BCn إلى ASTC 4x4 عبر مسار basisu؛ مسار compute shader القديم اختياري عبر `DXVM_BCN_LEGACY=1` |
| استعلام دعم BCn | تُترجم `vkGetPhysicalDeviceFormatProperties2` من BCn إلى ASTC، ليرى DXVK 2.x/3.x الدعم |
| views sRGB لـ BCn | يُحفظ view ASTC sRGB فوق صورة UNORM كصيغة view متوافقة |
| `dualSrcBlend` | تُعاد كتابته إلى عوامل single-source مع حالة منسوخة بعمق |
| `fillModeNonSolid` | تُربط أوضاع line وpoint بـ fill |
| `multiViewport` | يُحدّ العدد وقت الأمر |
| `shaderClipDistance` / `shaderCullDistance` | تُعلن لـ DXVK 1.10.3 (مطلوبة) وتُخفَّض عبر SPIRV-Tools المطبق عليه patch |
| `VK_EXT_robustness2` | robustness أساسي مع استبدال resource وهمي |
| `VK_KHR_load_store_op_none` | تُترجم `NONE` إلى `DONT_CARE` |
| `VK_KHR_maintenance5/6` | تُمرَّر إلى المكافئات الأساسية |
| `VK_KHR_present_wait` | معطّل افتراضيًا؛ blob الخاص بـ Mali يفشل في `vkWaitForPresentKHR` |
| العرض | Mesa WSI البرمجي افتراضيًا؛ AHB WSI الأصلي اختياري عبر `DXVM_WSI_AHB=1` (قد يتجمد NFS MW تحت DXVK 3.1.1) |
| Depth clip | يُحاكى لـ DXVK 3.x فقط؛ ويُخفى عن DXVK 1.10.3 ليطابق wrapper الأصلي |

لا تُخفِ أبدًا ميزات clip/cull عن DXVK 1.10.3: فهو يرفض FL 11_0 و10_1 و10_0 عندما تكون false. الحل هو التخفيض، لا إزالة الميزة.

راجع [مصفوفة الفجوات](docs/gap-matrix.md) و[فحص الجهاز](docs/device-probe.txt).

<details>
<summary>متغيرات البيئة</summary>

WSI البرمجي من Mesa مفعّل افتراضيًا؛ لا حاجة إلى `DXVM_WSI_AHB`. عيّن `DXVM_WSI_AHB=1` فقط لمسار عرض AHB الأصلي.

| المتغير | القيم | الوظيفة |
|---|---|---|
| `DXVM_WSI_AHB` | `1`, `0` (الافتراضي) | `1` يفرض مسار العرض AHB الأصلي؛ `0` أو عدم التعيين يستخدم WSI البرمجي من Mesa |
| `DXVM_BCN_PATH` | `full` (الافتراضي), `pure` | `full`: تُحوَّل كل نسيج BCn إلى ASTC. `pure`: فك الترميز إلى RGBA8 على المعالج |
| `DXVM_BCN_LEGACY` | `1`, `0` (الافتراضي) | `1` يستخدم مسار compute shader القديم، مثل `DXVM_BCN_PATH=pure` |
| `DXVM_NO_ARRAY_RGBA` | `1`, `0` (الافتراضي) | `1` يفرض `DXVM_BCN_PATH=full` |
| `DXVM_NO_BINDFLUSH` | `1`, `0` (الافتراضي) | `1` يتجاوز تحديث واصفات uniform-buffer قبل bind graphics (مفتاح للتشخيص) |
| `DXVM_BCN_ASTC_DIAG` | `1`, `0` (الافتراضي) | `1` يطبع علامات التحويل `[BCN-ASTC]` |
| `DXVM_BCN_ARTIFACTS` | `1`, `0` (الافتراضي) | `1` يكتب artifact التحويل إلى القرص |
| `ADRENOTOOLS_DRIVER_PATH` | مسار مجلد أو ملف | مكان مشغل Vulkan الحقيقي: مجلد أو ملف المشغل نفسه |
| `ADRENOTOOLS_DRIVER_NAME` | اسم ملف المشغل، مثل `libvulkan_panvk.so` | اسم المشغل داخل `ADRENOTOOLS_DRIVER_PATH` |
| `ADRENOTOOLS_HOOKS_PATH` | مسار مجلد | مجلد مكتبات hook الخاصة بـ adrenotools |
| `USE_VVL` | `1`, `0` (الافتراضي) | `1` يمر عبر Vulkan Validation Layers المعترضة |
| `DXVM_LOG_LEVEL` | `error` (الافتراضي), `trace`, `debug`, `verbose`, `all` | مستوى تفصيل سجل wrapper. عدم التعيين يعني `error`؛ أي قيمة أخرى توقف السجل |
| `DXVM_CMD_LOG_LEVEL` | `none` (الافتراضي), `name`, `all` | تفصيل سجل الأوامر. `name` يسجل أسماء entrypoint، و`all` يضيف الوسائط ويبطئ الإطار كثيرًا |
| `DXVK_HUD` | `0` (الافتراضي), `1` أو قائمة HUD من DXVK | عرض HUD من DXVK. اتركه فارغًا لأقصى FPS |
| `DXVK_LOG_LEVEL` | مستويات DXVK، مثل `none`, `error`, `warn`, `info`, `debug` | مستوى تفصيل سجل DXVK |
| `MESA_LOG` | أعلام تصحيح Mesa مفصولة بفواصل، مثل `wsi` | تشخيص Mesa |
| `MESA_LOG_FILE` | مسار ملف | الملف الذي يستقبل سجل Mesa |

المتغيرات المنطقية تقرأ `1` و`0` فقط. أي نص آخر أو عدم التعيين يبقي القيمة الافتراضية.

لتشغيل نظيف، اترك Environment Variables فارغة. ألغِ ضبط `DXVK_HUD` و`DXVK_LOG_LEVEL` و`DXVM_LOG_LEVEL` و`DXVM_CMD_LOG_LEVEL`.

لا تضبط `VK_INSTANCE_LAYERS` أو `VK_LOADER_LAYERS_ENABLE` أو `VK_LOADER_LAYERS_ALLOW` أو `VK_LOADER_LAYERS_DISABLE` أو `MESA_VK_WSI_DEBUG`. هذا البناء يعالجها داخليًا.

`dxvk.conf` الموصى به لاستقرار Mali:

```ini
dxvk.numCompilerThreads = 1
dxvk.numAsyncThreads = 1
dxvk.enableStateCache = True
```

</details>

<details>
<summary>البناء من المصدر</summary>

يحتوي المستودع على وحدة ICD DXVM وpatches الخاصة بـ Mesa وسكربتات التغليف واختبارات التحقق. طبّقها فوق مراجعة Mesa المسجلة في `patches/mesa-revision.txt`:

```sh
git clone https://gitlab.freedesktop.org/mesa/mesa
git clone https://github.com/danzfadlullah/DXVM
cd mesa
git checkout 681b4df9a55dd94315f87011ea9a6ec27d3a96bb
git am ../DXVM/patches/mesa-681b4df9/*.patch
# ضع مكتبات SPIRV-Tools الثابتة المطبق عليها patch في src/vulkan/dxvm/lib/
# (راجع docs/build.md للمتطلبات)

meson setup build-dxvm-android --cross-file ../DXVM/scripts/meson-android-aarch64.txt \
  -Dvulkan-drivers=dxvm -Dgallium-drivers= -Dopengl=false \
  -Dgles1=false -Dgles2=false -Dvulkan-layers= -Dtools= \
  -Dplatforms=android,x11 -Dandroid-stub=true -Dllvm=false \
  -Dplatform-sdk-version=35 -Ddxvm-patched-spirv-tools=true
ninja -C build-dxvm-android src/vulkan/dxvm/libvulkan_wrapper.so
python3 ../DXVM/scripts/package_dxvm.py \
  --so build-dxvm-android/src/vulkan/dxvm/libvulkan_wrapper.so \
  --out dxvm-v0.6.1.tzst
```

توجد اختبارات smoke على المضيف واختبارات entrypoint وdispatch وcontract في `tests/dxvm/` و`scripts/verify_dxvm.sh`.

</details>

## القيود المعروفة

- ما زال التحقق من BC4 وBC5 (ATI1/ATI2) على D3D9 يُبلغ عن اختلاف. تحويل BCn إلى ASTC نفسه تم التحقق من صحته؛ والفرق في مسار sampling وإعادة القراءة على D3D9.
- عروض مصفوفة نسيج BCn والعروض ثلاثية الأبعاد التي تُسحب عبر SRV لكل طبقة ما زالت سوداء؛ وسحب SRV للمصفوفة الكاملة يعمل على مسار ASTC (الافتراضي في v0.5.19) وعبر مسار RGBA8 (`DXVM_BCN_PATH=pure`). سحب BCn ثنائي الأبعاد صحيح.
- قد يتجمد عرض AHB الأصلي (`DXVM_WSI_AHB=1`) في Need for Speed Most Wanted تحت DXVK 3.1.1. اترك WSI البرمجي الافتراضي لتلك اللعبة.
- D3D12 يحتاج vkd3d-proton، لا DXVK.

## الفروع والإصدارات

- `main`: v0.6.1، خط مصدر DXVK 2.x/3.x.
- `mesa`: شجرة Mesa كاملة مع patches DXVM؛ تُستخدم لبناء wrapper.
- وسم الإصدار `dxvm-v0.6.1` هو الإصدار الحالي.

## الشكر والترخيص

مُستمد من [Mesa](https://gitlab.freedesktop.org/mesa/mesa) و[leegao/bionic-vulkan-wrapper](https://github.com/leegao/bionic-vulkan-wrapper) وSPIRV-Tools وVulkan Loader. يتبع DXVM تراخيص مصادره الأصلية؛ راجع رؤوس SPDX في كل ملف و[LICENSE](LICENSE) و[NOTICE](NOTICE) لملاحظات الاشتقاق من المصدر وتأليف الذكاء الاصطناعي.
