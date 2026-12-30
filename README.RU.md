# Разблокировка CMP 50HX

Репозиторий устанавливает открытый модуль ядра NVIDIA 610.43.03 и EFI-инструменты для карт CMP 50HX с GPU TU102.

## Что это?

Здесь собраны патчи Linux-драйвера и EFI-инструменты. Патчи добавляют поддержку compute, PCIe, ReBAR и P2P для проверенных карт CMP 50HX.

## Что вы получите?

- Полноскоростной FP32 и DP4A через EFI- и драйверный пути.
- NVUU RC6 в режиме all-off открыл 58, 60 и 60 SM на трёх проверенных картах.
- Linux-тренер поднимает Gen3 x16 на картах с Gen3 upstream-портами. Порт, ограниченный Gen2, остаётся на Gen2.
- Драйвер поддерживает ReBAR 16 GiB и сообщает 56 RT-ядер через поддерживаемые API. Это число не доказывает работу RT-ядер.
- P2P между проверенными парами карт.

## Измеренный прирост

Таблица сравнивает закрытый baseline с 56 SM и совместный TPC + PCIe результат. Тест использовал NVIDIA 610.43.03, ядро 7.2.9-cmp50hx, лимит 170 W и FP32 SGEMM при N=8192.

| GPU BDF | SMs | PCIe link | Locked baseline | Combined median | Change |
|---|---:|---|---:|---:|---:|
| `0000:03:00.0` | 58 | Gen3 x16 | 12.285 TFLOPS | 12.757 TFLOPS | +3.84% |
| `0000:04:00.0` | 60 | Gen3 x16 | 12.004 TFLOPS | 12.667 TFLOPS | +5.52% |
| `0000:06:00.0` | 60 | Gen2 x1 | 12.854 TFLOPS | 13.535 TFLOPS | +5.30% |
| Mean | — | — | 12.381 TFLOPS | 12.986 TFLOPS | +4.89% |

`0000:06:00.0` остаётся на Gen2 x1, потому что его upstream-порт поддерживает только Gen2 x1. Персональные результаты и условия теста описаны в [Linux Gen3 guide](docs/LINUX-GEN3.RU.md).

## Быстрая установка

### Linux

Клонируйте репозиторий и запустите исходный установщик:

```bash
git clone https://github.com/xrip/cmp50hx-unlock.git
cd cmp50hx-unlock
sudo bash install.sh --idle-governor
```

Установщик задаёт защищённый параметр TPC handoff и параметры RM для Gen3. Он не устанавливает внешний NVUU EFI или Gen3 boot trainer.

1. Отдельно установите NVUU RC6 EFI. Задайте `tpc_unlock=all-off` и `quadro=false`. Настройте передачу управления Linux-загрузчику.
2. По [руководству Linux Gen3](docs/LINUX-GEN3.RU.md) замените Gen2-сервис на Gen3-тренер.
3. Поставьте NVUU EFI первой записью в `BootOrder`. Оставьте `50HX Unlock` второй, как резервный вариант.
4. Перезагрузите хост. Не выгружайте и не перезагружайте модули NVIDIA после EFI-записей.

Совместный TPC и Gen3 проверен холодной загрузкой на трёх картах. Полная процедура и проверки — в [Linux Gen3 guide](docs/LINUX-GEN3.RU.md#combined-tpc-and-pcie-validation).

Для опубликованных `.run` потребуется новый релиз, чтобы включить эти изменения установщика. Для совместного режима используйте исходный установщик из `master`.

### Windows

Для стандартной EFI-разблокировки вычислений используйте [последний Windows-релиз](../../releases/latest). Совместный NVUU TPC + Linux Gen3 маршрут проверен только на Linux.

## Подробности

- [Linux TPC и PCIe](docs/LINUX-GEN3.RU.md#combined-tpc-and-pcie-validation)
- [История патчей и доказательства](docs/CMP50HX.md)
- [EFI-разблокировка репозитория](efi-unlock/README.md)
- [Поддержка карт 20 GB](docs/20GB_RU.md)
- [Настройка P2P](docs/P2P.md)
- [Исходники патчей](patches/cmp50hx/)
- [English README](README.md)
