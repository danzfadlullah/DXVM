# DXVM

**Mali के लिए DirectX से Vulkan तक।** एक Vulkan-on-Vulkan ICD जो Mali GPU पर DXVK को चलने देता है, Winlator और Bannerlator के लिए बनाया गया।

[![Release](https://img.shields.io/github/v/release/danzfadlullah/DXVM?label=release)](https://github.com/danzfadlullah/DXVM/releases)
[![License](https://img.shields.io/github/license/danzfadlullah/DXVM?label=license)](LICENSE)
[![Platform](https://img.shields.io/badge/platform-Android%20arm64-555)](docs/device-probe.txt)
[![DXVK](https://img.shields.io/badge/DXVK-3.1.1-478AD6)](https://github.com/doitsujin/dxvk)

**English** · [Bahasa Indonesia](README.id.md) · [中文](README.zh.md) · [العربية](README.ar.md) · [Русский](README.ru.md) · [हिन्दी](README.hi.md)

[यह क्या है](#यह-क्या-है) · [स्थिति](#स्थिति) · [इंस्टॉल](#त्वरित-शुरुआत) · [समर्थित](#समर्थित) · [कवरेज](#यह-क्या-कवर-करता-है) · [सीमाएँ](#ज्ञात-सीमाएँ)

## यह क्या है

DXVM, DXVK और असली Mali ड्राइवर के बीच बैठता है। यह Mali द्वारा उजागर न की गई Vulkan सुविधाएँ (जैसे block-compressed टेक्सचर, clip और cull दूरी, dual-source blend, और multi-viewport) कवर करता है, फिर बाकी ड्राइवर को फ़ॉरवर्ड करता है। यह Mesa के X11 WSI के माध्यम से प्रस्तुत करता है (डिफ़ॉल्ट रूप से software; native AHardwareBuffer WSI `DXVM_WSI_AHB=1` के साथ opt-in है)।

DXVM Vulkan layer नहीं है। Loader इसे ICD के रूप में देखता है, और DXVM काम असली ड्राइवर को फ़ॉरवर्ड करता है।

![Windows गेम के D3D9, D3D11, D3D12 या OpenGL कॉल Vulkan में बदले जाते हैं, DXVM ICD से गुज़रते हैं, और Mali blob या PanVK ड्राइवर तक पहुँचते हैं](docs/architecture-final.svg)

## स्थिति

**v0.6.0** वर्तमान रिलीज़ है (DXVK 2.x/3.x समर्थन लाइन)।

- **नेटिव सिंक ऑब्जेक्ट (v0.5.20)।** `VkSemaphore` और `VkFence` अब DXVM के स्वामित्व वाले Mesa ऑब्जेक्ट हैं जिनकी स्थायी सिंक डाउनस्ट्रीम सेमाफ़ोर या फ़ेंस द्वारा समर्थित है (`docs/architecture-native-driver.md` का चरण 1)। Mesa WSI अपना टेम्पररी DXVM के अपने ऑब्जेक्ट से जोड़ता है, इसलिए acquire सेमाफ़ोर नेटिव रूप से सिग्नल होता है और मैन्युअल सिग्नल हटा दिया गया है। सबमिट रूपांतरण डाउनस्ट्रीम हैंडल अग्रेषित करता है और WSI टेम्पररी पर प्रतीक्षा छोड़ देता है, जो पहले से सिग्नल होने का अर्थ रखती है। PanVK (DX9 32/0, DX11 69/3) और Mali blob पर सत्यापित, v0.5.15 बेसलाइन के विरुद्ध कोई प्रति-केस रिग्रेशन नहीं।
- **बाहरी ड्राइवर (PanVK) समर्थन अभी भी प्रायोगिक है (v0.5.20)।** PanVK डाउनस्ट्रीम के साथ DXVM अब native-baseline परिणामों तक पहुँचता है (BCnBench DX9 32/0, DX11 69/3, DX12 93/1), लेकिन यह मार्ग प्रायोगिक ही रहता है: BC टेक्सचर और पाइपलाइन निर्माण DXVM पास-थ्रू के माध्यम PanVK के मूल पथों पर निर्भर करता है (Mali-विशिष्ट शेडर पास, डिस्क्रिप्टर फ्लश और DX9 पाइप गार्ड केवल उन्हीं ड्राइवरों के लिए गेटेड रहते हैं जिन्हें उनकी आवश्यकता है), एक्सटेंशन विज्ञापन रनटाइम Android-अनुमत सेट तक फ़िल्टर किया गया है ताकि सख्त Mesa डाउनस्ट्रीम डिवाइस निर्माण स्वीकार करें, और WSI acquire सेमाफ़ोर DXVM के स्वामित्व वाले सिंक ऑब्जेक्ट के माध्यम से नेटिव रूप से सिग्नल किया जाता है। PanVK-विशिष्ट पथों पर खुरदरे किनारे अपेक्षित हैं (जैसे इन-प्रोसेस पहली कोल्ड कंपाइल धीमी होना); Mali blob ही प्राथमिक सत्यापित लक्ष्य बना रहता है।
- **Legacy pure पथ सुधारा गया (v0.5.18)।** `pure` BCn पथ (RGBA8 में CPU डिकोड) अब BC6H/BC7, विषम आकार और 3D अपलोड को सही ढंग से संभालता है; BC7 sRGB व्यू sRGB फ़ॉर्मेट पर लैंड होते हैं। शेष pure-विशिष्ट विसंगतियाँ: `lifecycle`/`image_to_image` केस फेल होते हैं।
- **BCn पथ चयनकर्ता (v0.5.17)।** `DXVM_BCN_PATH=full|pure` एमुलेशन पथ चुनता है (डिफ़ॉल्ट `full`)। पुराने उपनाम `DXVM_BCN_LEGACY=1` (=pure) और `DXVM_NO_ARRAY_RGBA=1` (=full) अभी भी काम करते हैं।
- **ऐरे/3D BCn टेक्सचर डिफ़ॉल्ट रूप से RGBA8 पर रूट होते हैं (v0.5.16)।** Mali blob पर ऐरे ASTC इमेज की सैंपल्ड रीड शून्य लौटाती है, और BC ऐरे का प्रति-परत SRV सैंपलिंग हर रूप में काला रहता है; इसलिए ऐरे/3D BC टेक्सचर अब RGBA8 इमेज में डिकोड होते हैं (किल-स्विच `DXVM_NO_ARRAY_RGBA=1`)। पूर्ण-ऐरे SRV सैंपलिंग सत्यापित रूप से काम करता है; 2D BCn टेक्सचर पूर्ण ASTC ट्रांसकोड बनाए रखते हैं।
- **DX9 अब FFP/इंस्टेंसिंग पाइपलाइन पर क्रैश नहीं होता (v0.5.15)।** DXVK-D3D9 फिक्स्ड-फंक्शन पाइपलाइन, जिनमें इंस्टेंस-रेट बाइंडिंग पर कई डमी एट्रिब्यूट होते हैं, Mali कंपाइलर को क्रैश कर देती थीं; रैपर अब इस ठीक सिग्नेचर को सुरक्षित रूप से अस्वीकार करता है (किल-स्विच `DXVM_NO_DX9_PIPE_GUARD=1`), इसलिए DX9 सूट उन केसों के फेल होने के साथ पूरा होता है, प्रोसेस मरने के बजाय। DX11/DX12 प्रभावित नहीं होते।
- **DXVK 3.1.1 Mali पर चलता है।** D3D11 और D3D9 शीर्षक शुरू होते हैं, रेंडर होते हैं, और प्रस्तुत होते हैं। [BCnBench](https://github.com/danzfadlullah/BCnBench) x64 (DX11 और DX9) और Need for Speed Most Wanted Black Edition (D3D9) के साथ सत्यापित।
- **BCn टेक्सचर अब Mali पर सही ढंग से सैंपल होते हैं (v0.5.14)।** BC से ASTC तक एंड-टू-एंड सैंपलिंग BCnBench DX11 (BC1/2/3/4/6H/7) के साथ सत्यापित। फ़िक्स: wrapper, graphics bind से ठीक पहले ट्रैक किए गए uniform-buffer डिस्क्रिप्टर दोबारा जारी करता है, जिससे Mali ड्राइवर के bind-समय डिस्क्रिप्टर स्नैपशॉट की भरपाई होती है।
- **BCn क्षमता `vkGetPhysicalDeviceFormatProperties2` के माध्यम से रिपोर्ट की जाती है**, जहाँ DXVK 2.x/3.x block-compressed समर्थन पूछता है।
- **sRGB BCn व्यू संरक्षित रहते हैं।** D3D9, UNORM रिसोर्स पर sampler state के साथ sRGB सक्षम करता है। ASTC री-राइट अब UNORM और sRGB व्यू फ़ॉर्मेट रखता है और माँगा गया व्यू अनुवाद करता है, जिससे sRGB डीकोड पुनः सही हो जाता है।
- **Maintenance5 layout क्वेरीज़ एमुलेट की जाती हैं।** Mali blob में `vkGetDeviceImageSubresourceLayoutKHR` नहीं है, जिसे DXVK 3.x DIRECT-map टेक्सचर के लिए बिना जाँच के बुलाता है; wrapper अब इसका उत्तर एक अस्थायी इमेज से देता है। इससे Naruto Storm 3 (DX11) में एक क्रैश ठीक हुआ। रिलीज़ पैकेज भी stripped है और `-Os` (~4.9 MB) के साथ बनाया गया है।
- **Direct3D 12 vkd3d-proton के माध्यम से काम करता है।** Mali पर FL 12.1 पर डिवाइस निर्माण सफल होता है: wrapper वह सतह प्रस्तुत करता है जिसकी vkd3d-proton को सख़्त आवश्यकता है (vertex attribute divisor, push descriptors, 1M update-after-bind सीमाओं के साथ descriptor indexing) और push descriptors एमुलेट करता है। BCnBench DX12 सूट के साथ सत्यापित; mesh shaders और ray tracing इस GPU पर समर्थित नहीं हैं।
- **स्वयं सत्यापित करना चाहते हैं?** [BCnBench](https://github.com/danzfadlullah/BCnBench) लें, वही BCn टेक्सचर बेंचमार्क जो ऊपर DX9/DX11 जाँचों में इस्तेमाल हुआ है।
- **`VK_KHR_present_wait` डिफ़ॉल्ट रूप से बंद है** क्योंकि Mali blob `vkWaitForPresentKHR` में फ़ॉल्ट करता है। पुनः सक्षम करने के लिए `NO_PRESENT_WAIT=0` सेट करें।
- **`vkCmdPipelineBarrier2` stencil-aspect फ़िक्सअप**, साथ ही DXVK 2.x/3.x के लिए ज़रूरी व्यापक maintenance5/6 फ़ॉरवर्डिंग।
- **BCn अपलोड रीड ऐप के अपने मैपिंग के माध्यम से जाते हैं**, और staging buffers केवल तभी नष्ट होते हैं जब queue खाली हो जाए। इससे DXVK 3.1.1 के तहत रुक-रुक कर टेक्सचर भ्रष्टाचार और झिलमिलाहट दूर हुई।
- सत्यापित DXVK 1.10.3 पथ अभी भी काम करता है।

### BCn एमुलेशन पथ

DXVM, Mali पर BCn टेक्सचर की एमुलेशन अपलोड के समय उन्हें परिवर्तित करके करता है, जहाँ BC समर्थित नहीं है। `DXVM_BCN_PATH` रणनीति चुनता है (डिफ़ॉल्ट `full`); पुराने एलियास `DXVM_BCN_LEGACY=1` (= `pure`) और `DXVM_NO_ARRAY_RGBA=1` (= `full`) अभी भी काम करते हैं:

| पथ | यह कैसे काम करता है | लाभ | कमियाँ |
|---|---|---|---|
| `full` (डिफ़ॉल्ट) | हर BCn टेक्सचर अपलोड पर ASTC 4x4 में ट्रांसकोड होता है (BC6H से ASTC HDR)। | सबसे कम मेमोरी (प्रति 4x4 ब्लॉक 16 बाइट, BCn के समान); नेटिव ASTC सैंपलिंग गति; पूर्ण-ऐरे SRV सैंपलिंग काम करती है। | BC ऐरे का प्रति-परत SRV सैंपलिंग और 3D वॉल्यूम सैंपलिंग Mali blob पर काला/कचरा लौटाते हैं (ज्ञात सीमाएँ देखें)। |
| `pure` | हर BCn टेक्सचर CPU पर RGBA8 में डिकोड होता है (BC6H के लिए RGBA16F); कहीं भी ASTC नहीं। | ट्रांसकोड हानि के बिना सटीक डिकोड (BC5 किनारा आर्टिफ़ैक्ट गायब हो जाता है); वहाँ काम करता है जहाँ ASTC पथ अनुपलब्ध हो। | सबसे अधिक मेमोरी (प्रति 4x4 ब्लॉक 64 बाइट, BC6H के लिए 128); legacy पथ की विसंगतियाँ बनी रहती हैं (`lifecycle`/`image_to_image` केस फेल होते हैं)। |

सत्यापित डिवाइस: Mali-G615 MC2 (`vendorID 0x13b5`, `deviceID 0xb8a31030`), ड्राइवर `v1.r44p1-01eac0...`, WineVulkan के माध्यम से Vulkan 1.3.247। DXVK और HUD डिवाइस को `DXVM(Mali-G615 MC2) 0.6.0` के रूप में देखते हैं।

*DXVM वर्तमान में केवल ऊपर दिए डिवाइस पर सत्यापित है। अन्य Mali GPU या ड्राइवर संस्करणों पर परिणाम भिन्न हो सकते हैं और इन्हें प्रयोगात्मक माना जाना चाहिए; कृपया जो आप देखते हैं उसकी रिपोर्ट करें।*

## त्वरित शुरुआत

1. [Releases](https://github.com/danzfadlullah/DXVM/releases) से `dxvm-v0.6.0.tzst` डाउनलोड करें।
2. ऐप-इन Wrapper Manager में इंपोर्ट करें, या `usr/` को container imagefs रूट में एक्सट्रैक्ट करें।
3. container या गेम के लिए Vulkan wrapper के रूप में **DXVM** चुनें।

<details>
<summary>पैकेज सामग्री</summary>

```text
usr/lib/libvulkan_wrapper.so
usr/lib/libdxvm_wsi_layer.so        # inert; no layer env vars needed
usr/lib/libadrenotools.so
usr/lib/lib{file_redirect_hook,hook_impl,main_hook,gsl_alloc_hook}.so
usr/lib/libc++_shared.so
usr/share/vulkan/icd.d/wrapper_icd.aarch64.json
usr/share/vulkan/explicit_layer.d/VkLayer_DXVM_WSI.json
```

</details>

## समर्थित

| DXVK | D3D9 | D3D11 | D3D12 |
|---|---|---|---|
| 3.1.1 | सत्यापित | सत्यापित | सत्यापित (vkd3d) |
| 1.10.3 | सत्यापित | सत्यापित | समर्थित नहीं |

DXVK 3.1.1 [BCnBench](https://github.com/danzfadlullah/BCnBench) x64 और NFS Most Wanted के साथ सत्यापित है। DXVK 1.10.3 अपने सत्यापित पथ पर बना रहता है।

## यह क्या कवर करता है

| क्षेत्र | रणनीति |
|---|---|
| BC1 से BC7 | basisu पथ के माध्यम से 4x4 पर BCn से ASTC ट्रांसकोड; legacy compute-shader पथ `DXVM_BCN_LEGACY=1` के साथ opt-in है |
| BCn क्षमता क्वेरी | `vkGetPhysicalDeviceFormatProperties2` को BCn से ASTC में अनुवादित किया जाता है, ताकि DXVK 2.x/3.x को समर्थन दिखाई दे |
| sRGB BCn व्यू | UNORM इमेज पर ASTC sRGB व्यू, संगत व्यू फ़ॉर्मेट के रूप में रखा गया |
| Cbuffer डिस्क्रिप्टर (DXVK 3.x) | प्रति set ट्रैक किए जाते हैं और graphics `CmdBindDescriptorSets2` से ठीक पहले दोबारा जारी किए जाते हैं (Mali ड्राइवर bind समय पर डिस्क्रिप्टर set स्नैपशॉट करता है) |
| `dualSrcBlend` | deep-copied स्टेट के साथ single-source फ़ैक्टरों में दोबारा लिखा गया |
| `fillModeNonSolid` | Line और point मोड fill में मैप होते हैं |
| `multiViewport` | कमांड समय पर क्लैंप किया गया |
| `shaderClipDistance` / `shaderCullDistance` | DXVK 1.10.3 को विज्ञापित (आवश्यक) और SPIRV-Tools से लोअर किया गया (Mali passes upstream v2026.5 पर पोर्ट किए गए) |
| `VK_EXT_robustness2` | कोर robustness और dummy-resource प्रतिस्थापन |
| `VK_KHR_load_store_op_none` | `NONE` का `DONT_CARE` में अनुवाद |
| `VK_KHR_maintenance5/6` | कोर समकक्षों को फ़ॉरवर्ड किया गया |
| `VK_KHR_present_wait` | डिफ़ॉल्ट रूप से अक्षम; Mali blob `vkWaitForPresentKHR` में फ़ॉल्ट करता है |
| प्रस्तुति | डिफ़ॉल्ट रूप से Mesa software WSI; native AHB WSI `DXVM_WSI_AHB=1` के साथ opt-in (DXVK 3.1.1 पर NFS MW फ़्रीज़ कर सकता है) |
| Depth clip | केवल DXVK 3.x के लिए एमुलेटेड; मूल wrapper से मेल खाने के लिए DXVK 1.10.3 से छिपाया गया |

DXVK 1.10.3 से clip/cull सुविधाएँ कभी न छिपाएँ: जब ये false होती हैं तो यह FL 11_0, 10_1, और 10_0 अस्वीकार कर देता है। Mali के लिए फ़िक्स हटाना नहीं, लोअर करना है।

[gap matrix](docs/gap-matrix.md) और [device probe](docs/device-probe.txt) देखें।

<details>
<summary>पर्यावरण चर</summary>

Mesa software WSI डिफ़ॉल्ट रूप से चालू है; किसी `DXVM_WSI_AHB` प्रविष्टि की आवश्यकता नहीं है। `DXVM_WSI_AHB=1` केवल native AHB present पथ के लिए सेट करें।

| चर | मान | अर्थ |
|---|---|---|
| `DXVM_WSI_AHB` | `1`, `0` (डिफ़ॉल्ट) | `1` मूल AHB प्रस्तुति पथ को बाध्य करता है; `0` या अनसेट होने पर Mesa सॉफ़्टवेयर WSI |
| `DXVM_BCN_PATH` | `full` (डिफ़ॉल्ट), `pure` | `full`: हर BCn टेक्सचर ASTC में ट्रांसकोड होता है। `pure`: CPU पर RGBA8 में डिकोड |
| `DXVM_BCN_LEGACY` | `1`, `0` (डिफ़ॉल्ट) | `1` पुराना compute shader पथ चुनता है, `DXVM_BCN_PATH=pure` के समान |
| `DXVM_NO_ARRAY_RGBA` | `1`, `0` (डिफ़ॉल्ट) | `1` `DXVM_BCN_PATH=full` को बाध्य करता है |
| `DXVM_NO_BINDFLUSH` | `1`, `0` (डिफ़ॉल्ट) | `1` graphics bind से पहले uniform-buffer डिस्क्रिप्टर फ़्लश छोड़ता है (ट्रबलशूटिंग स्विच) |
| `DXVM_BCN_ASTC_DIAG` | `1`, `0` (डिफ़ॉल्ट) | `1` `[BCN-ASTC]` ट्रांसकोड मार्कर छापता है |
| `DXVM_BCN_ARTIFACTS` | `1`, `0` (डिफ़ॉल्ट) | `1` ट्रांसकोड artifact डिस्क पर लिखता है |
| `ADRENOTOOLS_DRIVER_PATH` | डायरेक्टरी या फ़ाइल पथ | असली Vulkan ड्राइवर कहाँ है: डायरेक्टरी या स्वयं ड्राइवर फ़ाइल |
| `ADRENOTOOLS_DRIVER_NAME` | ड्राइवर फ़ाइल नाम, जैसे `libvulkan_panvk.so` | `ADRENOTOOLS_DRIVER_PATH` के भीतर ड्राइवर का नाम |
| `ADRENOTOOLS_HOOKS_PATH` | डायरेक्टरी पथ | adrenotools hook लाइब्रेरी की डायरेक्टरी |
| `USE_VVL` | `1`, `0` (डिफ़ॉल्ट) | `1` इंटरसेप्ट किए गए Vulkan Validation Layers से गुज़रता है |
| `DXVM_LOG_LEVEL` | `error` (डिफ़ॉल्ट), `trace`, `debug`, `verbose`, `all` | wrapper लॉग का विस्तार। अनसेट का अर्थ `error`; अन्य कोई मान लॉग बंद कर देता है |
| `DXVM_CMD_LOG_LEVEL` | `none` (डिफ़ॉल्ट), `name`, `all` | कमांड लॉग का विस्तार। `name` केवल entrypoint नाम, `all` आर्ग्युमेंट भी, और फ़्रेम काफ़ी धीमा होता है |
| `DXVK_HUD` | `0` (डिफ़ॉल्ट), `1`, या DXVK HUD सूची | DXVK का HUD। अधिकतम FPS के लिए खाली छोड़ें |
| `DXVK_LOG_LEVEL` | DXVK स्तर, जैसे `none`, `error`, `warn`, `info`, `debug` | DXVK लॉग का विस्तार |
| `MESA_LOG` | कॉमा से अलग Mesa डिबग फ़्लैग, जैसे `wsi` | Mesa डायग्नोस्टिक्स |
| `MESA_LOG_FILE` | फ़ाइल पथ | वह फ़ाइल जिसमें Mesa लॉग जाता है |

बूलियन चर केवल `1` और `0` पढ़ते हैं। अन्य कोई टेक्स्ट या अनसेट होना डिफ़ॉल्ट रखता है।

साफ़ रन के लिए, Environment Variables खाली छोड़ें। `DXVK_HUD`, `DXVK_LOG_LEVEL`, `DXVM_LOG_LEVEL`, और `DXVM_CMD_LOG_LEVEL` अनसेट करें।

`VK_INSTANCE_LAYERS`, `VK_LOADER_LAYERS_ENABLE`, `VK_LOADER_LAYERS_ALLOW`, `VK_LOADER_LAYERS_DISABLE`, या `MESA_VK_WSI_DEBUG` सेट न करें। यह बिल्ड इन्हें आंतरिक रूप से संभालता है।

Mali स्थिरता के लिए अनुशंसित `dxvk.conf`:

```ini
dxvk.numCompilerThreads = 1
dxvk.numAsyncThreads = 1
dxvk.enableStateCache = True
```

</details>

<details>
<summary>स्रोत से बिल्ड करें</summary>

रिपॉजिटरी में DXVM ICD मॉड्यूल, Mesa पैच, पैकेजिंग स्क्रिप्ट्स, और सत्यापन परीक्षण हैं। इसे `patches/mesa-revision.txt` में दिए Mesa रिवीज़न पर लागू करें:

```sh
git clone https://gitlab.freedesktop.org/mesa/mesa
git clone https://github.com/danzfadlullah/DXVM
cd mesa
git checkout 681b4df9a55dd94315f87011ea9a6ec27d3a96bb
git am ../DXVM/patches/mesa-681b4df9/*.patch
# SPIRV-Tools स्टैटिक लाइब्रेरीज़ (upstream v2026.5 + Mali passes) src/vulkan/dxvm/lib/ में रखें
# (आवश्यकताओं के लिए docs/build.md देखें)

meson setup build-dxvm-android --cross-file ../DXVM/scripts/meson-android-aarch64.txt \
  -Dvulkan-drivers=dxvm -Dgallium-drivers= -Dopengl=false \
  -Dgles1=false -Dgles2=false -Dvulkan-layers= -Dtools= \
  -Dplatforms=android,x11 -Dandroid-stub=true -Dllvm=false \
  -Dplatform-sdk-version=35 -Ddxvm-patched-spirv-tools=true
ninja -C build-dxvm-android src/vulkan/dxvm/libvulkan_wrapper.so
python3 ../DXVM/scripts/package_dxvm.py \
  --so build-dxvm-android/src/vulkan/dxvm/libvulkan_wrapper.so \
  --out dxvm-v0.6.0.tzst
```

होस्ट स्मोक बिल्ड और entrypoint, dispatch, और contract परीक्षण `tests/dxvm/` और `scripts/verify_dxvm.sh` में रहते हैं।

</details>

## ज्ञात सीमाएँ

- D3D9 पर BC4 और BC5 (ATI1/ATI2) सत्यापन में अभी भी बेमेल रिपोर्ट होता है। BCn से ASTC ट्रांसकोड स्वयं सही सत्यापित है; अंतर D3D9 सैंपलिंग और रीडबैक पथ में है।
- प्रति-परत SRV के माध्यम से सैंपल किए गए BCn टेक्सचर ऐरे और 3D व्यू अभी भी काले हैं; पूर्ण-ऐरे SRV सैंपलिंग ASTC पथ (v0.5.19 डिफ़ॉल्ट) और RGBA8 रूट (`DXVM_BCN_PATH=pure`) दोनों पर काम करती है। 2D BCn सैंपलिंग सही है।
- Native AHB present (`DXVM_WSI_AHB=1`) DXVK 3.1.1 के तहत Need for Speed Most Wanted को फ़्रीज़ कर सकता है। उस शीर्षक के लिए डिफ़ॉल्ट software WSI छोड़ें।
- D3D12 के लिए DXVK नहीं, vkd3d-proton आवश्यक है।

## शाखाएँ और रिलीज़

- `main`: v0.6.0, DXVK 2.x/3.x स्रोत लाइन।
- `mesa`: DXVM पैच लागू सहित पूर्ण Mesa ट्री; यही wrapper बिल्ड करता है।
- रिलीज़ टैग `dxvm-v0.6.0` वर्तमान रिलीज़ है।

## क्रेडिट और लाइसेंस

[Mesa](https://gitlab.freedesktop.org/mesa/mesa), [leegao/bionic-vulkan-wrapper](https://github.com/leegao/bionic-vulkan-wrapper), SPIRV-Tools, और Vulkan Loader से पोर्ट किया गया। DXVM अपने अपस्ट्रीम स्रोतों के लाइसेंसों का पालन करता है; व्यक्तिगत फ़ाइलों में SPDX हेडर, [LICENSE](LICENSE), और अपस्ट्रीम स्रोत व AI-लेखन नोट्स के लिए [NOTICE](NOTICE) देखें।
