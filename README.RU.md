# Разблокировка CMP 50HX

## Что это?

Репозиторий собирает и устанавливает патченные открытые модули ядра NVIDIA 610.43.03 для CMP 50HX с GPU TU102. Здесь также есть EFI-инструменты и Linux-тренеры PCIe.

## Что вы получите?

- Полноскоростной FP32 и DP4A через EFI-путь репозитория.
- Больше активных SM через NVUU all-off TPC-путь.
- Автоматический выбор PCIe для каждой карты. Тренер выбирает максимальное поколение, которое поддерживают GPU и upstream-порт. При ошибке тренировки он снижает скорость.
- ReBAR 16 GiB по умолчанию и опциональный размер 32 GiB.
- P2P-capability сообщает `OK` для проверенных пар карт. Тест передачи данных не проводился.
- Отчёт о 56 RT-ядрах через поддерживаемые API. Это не доказывает работу физических RT-ядер.

## Максимальные подтверждённые результаты

Полная конфигурация TU102 содержит 72 SM. Это число указывает дизайн-чип NVIDIA в [Turing whitepaper](https://images.nvidia.com/aem-dam/en-zz/Solutions/design-visualization/technologies/turing-architecture/NVIDIA-Turing-Architecture-Whitepaper.pdf). Это не подтверждённый результат разблокировки CMP 50HX.

Лучший проверенный результат NVUU all-off на CMP 50HX — 60 SM. Три тестовые карты показали 58, 60 и 60 SM. Считайте 60 лучшим подтверждённым результатом этого маршрута, а не гарантией для каждой карты. Проверенный путь не включал полностью отключённую GPC.

Linux-тренер выбирает максимальное поколение PCIe, которое заявляют обе стороны. Он проверяет тренировку каждого линка. Карта остаётся на Gen2, если GPU или upstream-порт не может поднять Gen3.

## Результаты на одной тестовой системе

Тест использовал три CMP 50HX, NVIDIA 610.43.03, ядро 7.2.9-cmp50hx и лимит 170 W. Benchmark использовал FP32 SGEMM при N=8192.

| GPU BDF | SMs | PCIe link | Locked baseline | Combined median | Change |
|---|---:|---|---:|---:|---:|
| `0000:03:00.0` | 58 | Gen3 x16 | 12.285 TFLOPS | 12.757 TFLOPS | +3.84% |
| `0000:04:00.0` | 60 | Gen3 x16 | 12.004 TFLOPS | 12.667 TFLOPS | +5.52% |
| `0000:06:00.0` | 60 | Gen2 x1 | 12.854 TFLOPS | 13.535 TFLOPS | +5.30% |
| Mean | — | — | 12.381 TFLOPS | 12.986 TFLOPS | +4.89% |

Upstream-порт `0000:06:00.0` поддерживает только Gen2 x1. SMID-probe нашёл 58, 60 и 60 уникальных SMID. FMA-probe не обнаружил ошибок.

## Быстрая установка

### Совместный TPC и PCIe маршрут в Linux

1. Клонируйте репозиторий и запустите исходный установщик:

   ```bash
   git clone https://github.com/xrip/cmp50hx-unlock.git
   cd cmp50hx-unlock
   sudo bash install.sh --idle-governor
   ```

2. Установите RC6 EFI из [nv-uefi-unlocker](https://github.com/physicsdolphin/nv-uefi-unlocker). Задайте `tpc_unlock=all-off` и `quadro=false`. Этот репозиторий не устанавливает NVUU.
3. По [руководству Linux Gen3](docs/LINUX-GEN3.RU.md) замените Gen2-сервис на Gen3-тренер.
4. Поставьте NVUU EFI-запись первой в `BootOrder`. Оставьте `50HX Unlock` второй, как резервный вариант.
5. Перезагрузите хост. Не выгружайте и не перезагружайте модули NVIDIA после EFI-записей.

Исходный установщик включает защищённый TPC handoff и Gen3 RM-опции. Опубликованным `.run`-архивам нужен новый релиз, чтобы получить эти изменения.

### Стандартная установка Windows

Используйте [последний Windows-релиз](../../releases/latest). Совместный NVUU TPC и Linux PCIe маршрут не проверялся на Windows.

## Подробные документы

- [Совместный TPC и PCIe маршрут в Linux](docs/LINUX-GEN3.RU.md#combined-tpc-and-pcie-validation)
- [История патчей и доказательства](docs/CMP50HX.md)
- [Исследования SM и fuse](findings.md)
- [EFI-разблокировка репозитория](efi-unlock/README.md)
- [Поддержка карт 20 GB](docs/20GB_RU.md)
- [Настройка P2P](docs/P2P.md)
- [Исходники патчей](patches/cmp50hx/)
- [English README](README.md)
