# Linux 5.10 для Redmi Note 9 Pro (joyeuse)

Порт ядра Qualcomm CLO **msm-5.10** (5.10.257) на Xiaomi Redmi Note 9 Pro Global: `joyeuse` / `miatoll`, Snapdragon 720G (SM7125, atoll-ab). Стоковое ядро телефона 4.14. Цель: Android 17, SuSFS v2.4.0 и поддержка APatch.

*English: a port of the Qualcomm CLO msm-5.10 kernel to the Redmi Note 9 Pro (joyeuse, SM7125), replacing the stock 4.14 kernel.*

> ⚠️ Проект в разработке. Прошивка на свой риск, сначала сделайте бэкап `boot` и `dtbo`.

## 🚫 Не воруйте

В этот порт вложено много времени. Хотите взять код в свой проект, **сначала спросите**: откройте Issue.

- **Нельзя** выдавать эту работу за свою.
- **Нельзя** удалять имена авторов, копирайты и историю коммитов.
- **Нельзя** выкладывать собранное ядро без исходников к нему.
- **Обязательно** указывайте автора (`evobmwevobmwl`) и ссылку на этот репозиторий.

Ядро Linux распространяется по лицензии **GPL-2.0**, и этот код тоже. Она разрешает использовать и менять исходники, поэтому «спросите сначала» это просьба автора, а не дополнительное условие лицензии. Но удалять чужие копирайты и раздавать сборки без исходников запрещает сама GPL-2.0.

*English: please ask before reusing this work (open an Issue), credit the author, keep all copyright notices and history, and publish the sources of any build you share. The code is licensed under GPL-2.0; asking first is a request, not an additional license term.*

## Состояние

| Часть | Состояние |
|---|---|
| Загрузка Android 17, экран, GPU, тачскрин | ✅ работает |
| Сеть и Bluetooth | ✅ работает |
| Батарея и зарядка | ✅ работает, лимиты пока снижены |
| Камеры | 🟡 все 5 сенсоров определяются, съёмка проверяется |
| Звук, внутреннее хранилище, вибрация | 🟡 исправлено, проверяется на телефоне |
| Фонарик, NFC, SD-карта | 🟡 добавлено, проверяется |
| Аппаратные видеокодеки (msm_vidc) | ❌ не портированы, используются программные |
| Сон, вытеснение задач GPU | ❌ в работе |

## Сборка

Нужны clang/LLVM 18 и `aarch64-linux-gnu-` binutils.

```sh
export ARCH=arm64 LLVM=1 LLVM_IAS=1 CROSS_COMPILE=aarch64-linux-gnu-
make O=out gki_defconfig
scripts/kconfig/merge_config.sh -O out out/.config arch/arm64/configs/vendor/joyeuse_5.10.config
make O=out olddefconfig
make O=out -j$(nproc) Image qcom/cust-atoll-ab.dtb
```

`image_size` ядра держим не больше 35,6 МиБ.

Главные файлы порта:

- `arch/arm64/boot/dts/qcom/atoll-5.10*.dtsi`, `cust-atoll-ab.dts`: дерево устройств
- `arch/arm64/configs/vendor/joyeuse_5.10.config`: настройки
- `drivers/soc/qcom/joyeuse_*.c`: совместимость с вендором 4.14 и диагностика загрузки
- `techpack/`: звук, камера, дисплей, модем

## Благодарности

- Qualcomm / CodeLinaro: msm-5.10 и techpack
- LineageOS и Xiaomi: исходники ядра 4.14 для sm6250 (miatoll)
- Awinic и Texas Instruments: драйверы AW8624 и TAS2562
- Авторы SuSFS, APatch / KernelPatch и AnyKernel3
- Сообщество Linux

Копирайты и авторы указаны в самих файлах.

## Лицензия

GPL-2.0, см. [`COPYING`](COPYING) и папку [`LICENSES`](LICENSES).
