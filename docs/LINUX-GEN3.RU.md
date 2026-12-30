# Активация PCIe Gen3 на CMP 50HX в Linux

Руководство описывает Linux-маршрут, который поднимает каждую CMP 50HX
(`10de:1e09`) до максимального поколения PCIe, которое поддерживают карта и
её upstream root-порт. На тестовом хосте две карты достигли Gen3 x16 при
`8.0 GT/s`. Одна карта достигла Gen2 x1 при `5.0 GT/s`. Схема использует
открытые модули ядра NVIDIA `610.43.03`. Здесь описаны патч драйвера,
Gen3 UEFI-payload, требования к BIOS, Linux RM-хелпер, загрузочный тренер и
systemd-юнит.

Английская версия: [`LINUX-GEN3.md`](LINUX-GEN3.md).

## A/B от полного стока до полного анлока

Этот A/B-тест прошёл 2026-12-30 на трёх картах CMP 50HX. В обоих режимах
использовались ядро `7.2.9-cmp50hx` и открытые модули NVIDIA `610.43.03`.
Разгон оставался одинаковым: лимит мощности `170 W`, смещение ядра `+0 MHz`
и смещение памяти `+1000 MHz`.

В стоковом запуске использовались сохранённые стоковые модули и обычная запись
загрузки Ubuntu `0000`. EFI-анлок, параметры модулей NVIDIA, Gen3-тренер и
idle-governor были выключены. В режиме полного анлока использовались NVUU с
`tpc_unlock=all-off` и `quadro=false`, совмещённый патченный драйвер и
Gen3-тренер. Тренер выбирал максимальный линк для каждой карты.

SHA-256 стокового `nvidia.ko`:
`7c6c36bb9403828f7d236f1101ff655f55e08bc0ec54a2fb22bf54933f86fc1e`.
SHA-256 совмещённого `nvidia.ko`:
`b8dd12704ec6167e260d4cbe846bc29fecbbc9b63bce276a81c5f94b42c1180d`.

В обоих запусках использовался ProjectPhysX OpenCL-Benchmark с коммитом
`088a4533ab92df18173ba73fa576b3e15d09a16d`. Один и тот же бинарный файл
проверял OpenCL-устройства `0`, `1` и `2`. После смены драйвера порядок
устройств изменился, поэтому результаты сопоставлены по PCI BDF. SHA-256
бинарного файла:
`b33c950f0f91d3360abfb640c77abb37f4f115d868597f127ad2b92f8b08fb83`.

| GPU BDF | SMs (stock → unlock) | PCIe link (stock → unlock) | FP32 TFLOPS (stock → unlock) | DP4A TIOP/s (stock → unlock) |
|---|---:|---|---:|---:|
| `0000:03:00.0` | 56 → 58 | Gen1 x16 → Gen3 x16 | 0.419 → 13.783 | 1.649 → 43.857 |
| `0000:04:00.0` | 56 → 60 | Gen1 x16 → Gen3 x16 | 0.417 → 14.132 | 1.649 → 44.394 |
| `0000:06:00.0` | 56 → 60 | Gen1 x1 → Gen2 x1 | 0.427 → 14.465 | 1.690 → 46.013 |
| Mean | — | — | 0.421 → 14.127 (+3,256%) | 1.663 → 44.755 (+2,592%) |

В стоковом режиме все три линка работали на Gen1: `2.5 GT/s`
(`2,500 MT/s`) на линию.
После анлока `0000:03:00.0` и `0000:04:00.0` работали на
`8.0 GT/s` (`8,000 MT/s`), а `0000:06:00.0` — на `5.0 GT/s`
(`5,000 MT/s`). Последняя карта остаётся на Gen2 x1, потому что её upstream
порт поддерживает только Gen2 x1.

OpenCL-тест измерил такую скорость передачи по PCIe:

| GPU BDF | Send (stock → unlock) | Receive (stock → unlock) | Bidirectional (stock → unlock) |
|---|---:|---:|---:|
| `0000:03:00.0` | 3.13 → 3.32 GB/s | 3.33 → 3.56 GB/s | 2.97 → 3.29 GB/s |
| `0000:04:00.0` | 3.08 → 3.30 GB/s | 3.34 → 3.54 GB/s | 1.48 → 1.64 GB/s |
| `0000:06:00.0` | 0.19 → 0.38 GB/s | 0.21 → 0.43 GB/s | 0.19 → 0.39 GB/s |

Benchmark оценивает поколение PCIe по измеренной пропускной способности и
предполагает ширину x16. Поэтому он сообщил Gen1 x16 даже для линка Gen3 x16,
который показал `nvidia-smi`. Этот расчёт описан в
[README benchmark](https://github.com/ProjectPhysX/OpenCL-Benchmark#measurements).
Для согласованного поколения и ширины линка используйте `nvidia-smi`.
Значения send, receive и bidirectional показывают измеренную скорость
передачи, а не сырую скорость линии.

Средняя скорость коалесцированного чтения памяти составила `543.84 GB/s` в
стоковом режиме и `543.46 GB/s` после анлока. Средняя скорость
коалесцированной записи составила `512.47 GB/s` и `505.05 GB/s`.

Стоковая P2P-матрица чтения и записи показала `GNS` (`GPU not supported`)
для каждой пары карт. После полного анлока обе матрицы показали `OK` для
каждой пары. Это проверка поддержки P2P со стороны драйвера. Скорость
передачи P2P не измерялась.

## Совместная проверка TPC и PCIe

Тест объединил RC6 EFI-загрузчик из [nv-uefi-unlocker](https://github.com/physicsdolphin/nv-uefi-unlocker) с Linux-маршрутом Gen3 из этого репозитория. Загрузчик использовал `tpc_unlock=all-off` и `quadro=false`.

Тест использовал ядро `7.2.9-cmp50hx` и открытые модули NVIDIA `610.43.03`. Драйвер получил параметр `cmp50_preunlocked_handoff=1`. Он выбрал стоковый GSP handoff только после успешной проверки регистров. Патч 11 сохранил ранний Gen3 retrain.

Модули загрузились при холодном старте. Проверка с горячей перезагрузкой модулей завершилась ошибкой GSP. Для этой схемы заранее установи файлы модулей и их параметры, затем перезагрузи хост.

| BDF GPU | Число SM | Итоговый линк | Скорость на линию |
|---|---:|---|---|
| `0000:03:00.0` | 58 | Gen3 x16 | `8.0 GT/s` / `8,000 MT/s` |
| `0000:04:00.0` | 60 | Gen3 x16 | `8.0 GT/s` / `8,000 MT/s` |
| `0000:06:00.0` | 60 | Gen2 x1 | `5.0 GT/s` / `5,000 MT/s` |

Upstream-порт `0000:06:00.0` заявляет только Gen2 x1. Тренер сообщил `CAP_LIMIT` для этой карты и оставил две другие карты на Gen3 x16.

В сохранённом тесте со стоковым драйвером линк был Gen1: `2.5 GT/s` (`2,500 MT/s`) на линию. Совместный тест поднял скорость до 3.2 раза на двух Gen3-линках и до 2 раз на Gen2-линке с ограничением. Это сырые скорости линка, не пропускная способность приложения.

SMID-probe обнаружил 58, 60 и 60 уникальных SMID. FMA-probe завершился без ошибок.

FP32 SGEMM-тест ниже показывает отдельное сравнение. Он использовал лимит мощности 170 W, размер N=8192, шесть прогревочных вызовов и пять измеренных групп по три вызова. Baseline уже снимал compute-троттлинг и содержал 56 SM на каждой карте. Для A/B от полного стока до полного анлока используйте результаты OpenCL выше.

| BDF GPU | 56-SM compute-unlocked baseline | Совместный режим | Изменение |
|---|---:|---:|---:|
| `0000:03:00.0` | 12.285 TFLOPS | 12.757 TFLOPS | +3.84% |
| `0000:04:00.0` | 12.004 TFLOPS | 12.667 TFLOPS | +5.52% |
| `0000:06:00.0` | 12.854 TFLOPS | 13.535 TFLOPS | +5.30% |
| Среднее | 12.381 TFLOPS | 12.986 TFLOPS | +4.89% |

Одна измеренная группа для `0000:03:00.0` показала 3.633 TFLOPS. Остальные четыре группы дали от 12.664 до 12.813 TFLOPS. Медиана составила 12.757 TFLOPS. Проверка результата прошла.

SGEMM-таблица показывает прирост TPC относительно compute-unlocked baseline с 56 SM. Она не измеряет общий прирост от полностью стоковой карты до совместного NVUU TPC и Gen3 режима.

## Проверенная конфигурация и результат

Последовательность проверена на хосте с тремя CMP 50HX:

| Параметр | Проверенное значение |
|---|---|
| Ядро | `6.8.0-136-generic` |
| Драйвер | Открытые модули NVIDIA `610.43.03` из этого репозитория |
| Проверенный артефакт | `610.43.03-6.8.0-136-generic-ca0e18d109eb` |
| GPU 0 → upstream | `0000:03:00.0 → 0000:00:03.0` |
| GPU 1 → upstream | `0000:81:00.0 → 0000:80:02.0` |
| GPU 2 → upstream | `0000:82:00.0 → 0000:80:03.0` |
| Итоговый линк | `8.0 GT/s PCIe x16` с обеих сторон всех трёх линков |
| SHA-256 проверенного EFI | `94a8c60097b4f24b143396b07797e2f5ce0f7bbe37d10e9c031c4fe721b2f4eb` |

Итоговое состояние проверялось при чистой загрузке и при обычной перезагрузке
без каких-либо команд обслуживания:

- все три GPU-линка и все три root-порта показывают `Speed 8GT/s (ok),
  Width x16 (ok)` и `EqualizationComplete+ EqualizationPhase1+`;
- `Target Link Speed` равен `8GT/s` (TLS=3) на обоих концах;
- загрузочный сервис пишет три строки `<BDF>: PASS, link at 8.0 GT/s PCIe` и
  `PASS_GEN3_TRAINED`;
- опциональный `llama-server.service` активен, `/health` отвечает HTTP 200;
- в журнале ядра нет NVRM Xid и нет AER на трёх GPU root-портах.

Реальная тренировка `8 GT/s` зависит от платы, BIOS, слота и качества
райзера. Это проверенный на конкретном железе маршрут, а не гарантия для
любой платы X99/X299.

## Почему в Linux понадобилась дополнительная последовательность

Патч `10-cmp50-early-gen3-retrain.patch` заставляет драйвер форка сохранять
Gen3-capability через загрузку GSP:

```text
CMP50_GEN3: EARLY_RETRAIN_DONE cap=00453d03 cap_after=00453d03 ...
CMP50_PCIE: ALREADY_ADOPTED at open cap=00453d03 target_gen=3
CMP50_GEN3: ADOPT_PASS mode=normal cap=00453d03 tries=0 gen=3
```

Это исправляет путь с `ADOPT_FAIL` и ограничением capability, но в Linux с
GSP-RM `610.43.03` штатный retrain драйвера всё равно оставляет линк на
`2.5 GT/s` или `5.0 GT/s`. Рабочий маршрут:

1. загрузить Gen3 EFI-payload;
2. дать патченному драйверу инициализировать все GPU;
3. дождаться, пока idle-governor форсирует `P8`;
4. запросить у NVIDIA RM Gen2 (`SET_PCIE_SPEED(2)`) — запрос успешен;
5. запросить у NVIDIA RM Gen3 (`SET_PCIE_SPEED(3)`) — на этой прошивке он
   возвращает `0x40 NV_ERR_INVALID_STATE`, **но всё равно взводит Gen3-цель
   GPU**;
6. запустить fork-хелпер policy/root-port retrain с `CMP50_PCIE_GEN=3`;
7. защёлкнуть `TLS=3` на GPU и upstream-порту и проверить `8.0 GT/s x16`.

Легко пропустить шаг 5. Без отклонённого RM-запроса `SET(3)` userspace-retrain
форка остаётся на Gen2, даже если root-порты заявляют Gen3. Это проверено на
чистой загрузке: без `SET(3)` получался Gen2, а в той же загрузке с `SET(3)`
все три карты поднялись на Gen3.

## Что нужно для работы

### 1. Настройки BIOS / IIO для root-портов

Каждый GPU root-порт должен заявлять Gen3. На проверенном хосте X99/Xeon E5
v4 использовались такие настройки для трёх портов:

| Сокет/порт | PCI BDF | Link Speed | Gen3 Eq Mode | Gen3 Linkup Flow | Gen3 Retrain Type |
|---|---|---|---|---|---|
| Socket 0 PcieD03F0 - Port 3A | `0000:00:03.0` | Gen3 | Advanced | Gen1->Gen2->Gen3 | Skip |
| Socket 1 PcieD02F0 - Port 2A | `0000:80:02.0` | Gen3 | Advanced | Gen1->Gen2->Gen3 | Skip |
| Socket 1 PcieD03F0 - Port 3A | `0000:80:03.0` | Gen3 | Advanced | Gen1->Gen2->Gen3 | Skip |

Путь в меню этой прошивки: `Advanced → IIO Configuration → IIO0
Configuration` (или `IIO1 Configuration`) → нужный порт. Пункт
`Gen3 Linkup Flow` может стать видимым только после установки
`Gen3 Eq Mode = Advanced`.

Проверь, что root-порты умеют Gen3, до дальнейших шагов:

```bash
for gpu in $(lspci -Dnnd 10de:1e09 | awk '{print $1}'); do
  up=$(basename "$(dirname "$(readlink -f /sys/bus/pci/devices/$gpu)")")
  echo "=== $gpu -> $up"
  lspci -s "$up" -vv | grep -E 'LnkCap:|LnkCap2:|LnkSta:|LnkCtl2:'
done
```

Ожидаемая capability root-порта:

```text
LnkCap: Speed 8GT/s, Width x16
LnkCap2: Supported Link Speeds: 2.5-8GT/s ...
```

Если `LnkCap` показывает `5GT/s`, а `LnkCap2` только `2.5-5GT/s`, сначала
исправь BIOS для этого порта: через Gen2-only root-порт userspace не сможет
поднять Gen3. Тренер отдельно проверяет возможности GPU и upstream-порта.
Если хотя бы одна сторона ограничивает карту Gen2, тренер пишет `CAP_LIMIT`,
оставляет эту карту на Gen2 и продолжает обучение Gen3-capable карт.

### 2. Gen3 UEFI-payload

Собери EFI из дерева форка. Код Gen3 уже есть в `efi-unlock/`: он открывает
privilege-гейты и снимает volatile Gen3 fuse-тени до загрузки ОС:

```bash
make efi
strings -el efi-unlock/50HXUNLK.EFI | grep -E '\[gen3(fuse|gates)\]'
```

У правильного payload есть маркеры `[gen3fuse]` и `[gen3gates]`, а после
загрузки он пишет в `/boot/efi/50hx_log.txt`:

```text
[50HX] *** UNLOCKED (SS0=0x88888888 SS1=0x8) ***
[gen3gates] DBG_PLM=0xffffffff XP3G_PLM0=0xffffffff (0xffffffff = open)
[gen3fuse] PASS restored=8 en=0x00000001 gen3=00000000/00000000/00000000 ...
```

EFI **не** выполняет Linux BAR0 policy/retrain. Не запускай старый
userspace Gen3-сервис до загрузки NVIDIA-драйвера: запись в BAR0 GPU, который
ещё не инициализирован драйвером, вызывает AER и оставляет GSP/RM в состоянии,
где Gen3 уже не тренируется.

Установи Gen3 EFI штатным установщиком из репозитория:

```bash
sudo bash efi-unlock/install-linux.sh
```

`install-linux.sh` копирует payload в `\EFI\50HX\50HXUNLK.EFI`, создаёт
запись загрузки `50HX Unlock`, ставит её первой в `BootOrder` и задаёт
`BootNext` на следующий запуск. На проверенном хосте существующая каноническая
запись уже указывала на `\EFI\50HX\50HXUNLK.EFI`, поэтому замена файла на
месте не меняла `BootOrder` (`BootCurrent: 0006`, `Boot0006 "50HX Unlock"`).
Secure Boot должен быть выключен либо EFI должен быть подписан сертификатом,
зачисленным в `db` прошивки; иначе прошивка не запустит payload.

### 3. Патченные модули ядра

В серию сборки входят патчи 10 и 11. Скрипт `build.sh` применяет оба патча.
Собери модули под текущее ядро:

```bash
bash build.sh
sudo test -d "artifacts/610.43.03-$(uname -r)" && echo artifact-present
```

Исходный установщик собирает патчи 10 и 11. Запусти его до холодной загрузки:

```bash
sudo bash install.sh --idle-governor
```

Установщик записывает `cmp50_pcie_gen3=1` и
`cmp50_preunlocked_handoff=1`. Патч 11 проверяет внешнее TPC-состояние перед
выбором стокового GSP handoff. Установщик также записывает два registry-параметра
NVIDIA, чтобы RM принимал запрос Gen3:

```conf
# /etc/modprobe.d/cmp50hx-unlock.conf
options nvidia cmp50_rebar_size=8 cmp50_pcie_gen3=1 cmp50_preunlocked_handoff=1 NVreg_EnablePCIeGen3=1 NVreg_RegistryDwords="RMPcieLinkSpeed=0x5"
```

Оставь значение `cmp50_rebar_size`, выбранное установщиком. На проверенном
хосте оно было `8` (BAR1 16 GiB). Без `NVreg_EnablePCIeGen3=1` и
`RMPcieLinkSpeed=0x5` RM `SET_PCIE_SPEED(3)` вернёт `0x56
NV_ERR_NOT_SUPPORTED` вместо `0x40`. После изменения модулей или опций
modprobe выполни `sudo depmod -a` и пересобери initramfs
(`sudo bash install-initramfs.sh`).

Драйвер должен показывать `cmp50_pcie_gen3=1` и быть из артефакта форка:

```bash
modinfo -F version nvidia
cat /sys/module/nvidia/parameters/cmp50_pcie_gen3
cat /sys/module/nvidia/parameters/cmp50_preunlocked_handoff
sudo grep -a -m1 -o 'CMP50_GEN3' "/lib/modules/$(uname -r)/updates/nvidia.ko"
```

Для совместной схемы установи NVUU EFI отдельно. Установщик репозитория его
не устанавливает. Поставь NVUU EFI-запись первой в `BootOrder`. Оставь
`50HX Unlock` следующей записью для отката. Номера записей зависят от хоста.
На тестовом хосте NVUU использовал Boot0005, а Boot0004 оставался вторым.

### 4. Пользовательские инструменты Linux

В репозитории лежат файлы, использованные на проверенном хосте:

| Файл | Куда установить | Назначение |
|---|---|---|
| `cmp50hx/cmp50hx-gen2.sh` | `/usr/local/sbin/cmp50hx-gen3` | Хелпер policy + upstream retrain форка; понимает `CMP50_PCIE_GEN=3` |
| `linux-gen3/cmp50hx-rm-pcie.c` | скомпилировать в `/usr/local/sbin/cmp50hx-rm-pcie` | Минимальный Linux legacy-RM хелпер для `SET_PCIE_SPEED(1/2/3)` |
| `linux-gen3/cmp50hx-gen3-train` | `/usr/local/sbin/cmp50hx-gen3-train` | Пошаговый Gen3-тренер / оркестратор |
| `linux-gen3/cmp50hx-gen3.service` | `/etc/systemd/system/cmp50hx-gen3.service` | Загрузочный systemd-юнит |
| `idle-governor/` | `cmp-idle-governor.service` | Форсирует P8 в простое; тренер ждёт P8 |

Нужные команды: `bash`, `systemctl`, `journalctl`, `lspci`, `setpci`,
`nvidia-smi`, `curl`, `modprobe`, `timeout` и `gcc`/`cc` на этапе сборки.
RM-хелпер содержит собственные определения ioctl/ABI и не требует NVIDIA SDK.

Установи хелперы, скомпилируй RM-хелпер и поставь unit:

```bash
sudo install -m 0755 cmp50hx/cmp50hx-gen2.sh /usr/local/sbin/cmp50hx-gen3

sudo cc -O2 -Wall -Wextra -Werror -std=c11 \
  linux-gen3/cmp50hx-rm-pcie.c -o /tmp/cmp50hx-rm-pcie
sudo install -m 0755 /tmp/cmp50hx-rm-pcie /usr/local/sbin/cmp50hx-rm-pcie

sudo install -m 0755 linux-gen3/cmp50hx-gen3-train /usr/local/sbin/cmp50hx-gen3-train
sudo install -m 0644 linux-gen3/cmp50hx-gen3.service /etc/systemd/system/cmp50hx-gen3.service

# Gen2-сервис и Gen3-тренер не должны работать одновременно.
sudo systemctl disable --now cmp50hx-gen2.service
sudo systemctl daemon-reload
sudo systemctl enable cmp-idle-governor.service
sudo systemctl enable cmp50hx-gen3.service
```

`cmp-idle-governor.service` устанавливается установщиком репозитория, но по
умолчанию не включается. Включи его на хостах, где CMP сами не переходят в P8;
тренер явно запускает его и до 90 секунд ждёт, пока все GPU покажут `P8`. Если
юнита нет вовсе, скрипт пишет предупреждение и всё равно ждёт P8, но для
надёжной загрузки нужен governor.

`llama-server.service` для тренировки не обязателен. Если юнит есть, тренер
останавливает его перед тренировкой, а после успеха запускает и ждёт `/health`
(по умолчанию `http://127.0.0.1:8080/health`). Если юнита нет, тренер успешно
завершается после проверки линков. Юнит и URL можно переопределить через
`CMP50HX_LLAMA_UNIT` и `CMP50HX_HEALTH_URL`.

Не используй userspace remove/rescan-хелпер (устаревший
`cmp50hx-gen3-rescan` с тестового хоста не входит в этот репозиторий):
remove/rescan уничтожает состояние GSP/RM, от которого зависит эта
последовательность. Старый `cmp50hx-gen2.service` и Gen3-тренер
взаимоисключающие.

## Загрузка и ожидаемое поведение

После установки EFI, модулей, хелперов и юнитов перезагрузи сервер:

```bash
sudo reboot
```

`cmp50hx-gen3.service` (Type=oneshot) при загрузке запускает
`/usr/local/sbin/cmp50hx-gen3-train`. Ожидаемый порядок:

1. загрузить или дождаться NVIDIA-драйвера и всех трёх CMP 50HX;
2. дождаться, пока все GPU покажут `P8` от idle-governor;
3. если каждый линк уже достиг своего поддерживаемого целевого поколения,
   защёлкнуть соответствующий `TLS`, не опуская линк (Gen3, если обе стороны
   поддерживают Gen3, или Gen2 при ограничении со стороны GPU/root-порта);
4. иначе для каждой GPU:
   - `SET_PCIE_SPEED(2)` → `status=0x0`, линк `5.0 GT/s x16`;
   - на Gen3-capable пути `SET_PCIE_SPEED(3)` → `status=0x40` (ожидаемо),
     линк остаётся Gen2;
   - пропустить Gen3-запрос, если GPU или upstream-порт заявляет только Gen2;
   - запустить `CMP50_PCIE_GEN=3 /usr/local/sbin/cmp50hx-gen3`;
   - выставить `TLS=3` на Gen3-capable GPU/upstream-порту или `TLS=2` на
     Gen2-capped пути;
5. записать `PASS, link at 8.0 GT/s PCIe` для Gen3-линков, `CAP_LIMIT` для
   Gen2-capped линков и `PASS_GEN3_TRAINED`, если каждая карта достигла своего
   поддерживаемого целевого поколения;
6. при наличии запустить `llama-server.service` и дождаться HTTP 200.

Успешный журнал выглядит так (время и PID различаются):

```text
cmp50hx-gen3-train: driver ready: 3 CMP 50HX: 0000:03:00.0 0000:81:00.0 0000:82:00.0
cmp50hx-gen3-train: all GPUs are in P8
cmp50hx-gen3-train: 0000:03:00.0: RM SET_PCIE_SPEED(2), attempt 1
cmp50hx-gen3-train: 0000:03:00.0: Gen2 link ready (5.0 GT/s PCIe)
cmp50hx-gen3-train: 0000:03:00.0: requesting Gen3 target via RM SET_PCIE_SPEED(3)
cmp50hx-gen3-train: 0000:03:00.0: RM SET_PCIE_SPEED(3) rejected (link Gen2); root-port retrain will finish the transition
cmp50hx-gen3-train: running fork policy/retrain helper with CMP50_PCIE_GEN=3
cmp50hx-gen3-train: 0000:03:00.0: PASS, link at 8.0 GT/s PCIe (upstream Gen3 x16, target TLS=3)
cmp50hx-gen3-train: PASS_GEN3_TRAINED: all 3 CMP 50HX cards at Gen3
cmp50hx-gen3-train: llama-server.service active; http://127.0.0.1:8080/health -> 200
```

На хосте с разными возможностями портов Gen2-capped карта не заставляет
тренер снижать скорость другой карты, достигшей Gen3. Сервис пишет
`CAP_LIMIT` для ограниченной карты и оставляет её на поддерживаемых Gen2 и
ширине.

Проверка сервиса:

```bash
systemctl status cmp50hx-gen3.service
journalctl -b -u cmp50hx-gen3.service --no-pager
```

## Проверка

### Состояние линков

Скорость и ширину можно безопасно прочитать из sysfs (только чтение, драйвер
при этом загружен):

```bash
printf '%-16s %-16s %-16s %-8s %-16s %-8s\n' GPU UPSTREAM GPU_LINK WIDTH UPSTREAM_LINK WIDTH
for gpu in $(lspci -Dnnd 10de:1e09 | awk '{print $1}'); do
  up=$(basename "$(dirname "$(readlink -f /sys/bus/pci/devices/$gpu)")")
  gs=$(cat "/sys/bus/pci/devices/$gpu/current_link_speed")
  gw=$(cat "/sys/bus/pci/devices/$gpu/current_link_width")
  us=$(cat "/sys/bus/pci/devices/$up/current_link_speed")
  uw=$(cat "/sys/bus/pci/devices/$up/current_link_width")
  printf '%-16s %-16s %-16s x%-7s %-16s x%-7s\n' "$gpu" "$up" "$gs" "$gw" "$us" "$uw"
done
```

Ожидаемый результат:

```text
0000:03:00.0     0000:00:03.0     8.0 GT/s PCIe    x16      8.0 GT/s PCIe    x16
0000:81:00.0     0000:80:02.0     8.0 GT/s PCIe    x16      8.0 GT/s PCIe    x16
0000:82:00.0     0000:80:03.0     8.0 GT/s PCIe    x16      8.0 GT/s PCIe    x16
```

Проверь возможности PCIe и состояние эквалайзера:

```bash
for gpu in $(lspci -Dnnd 10de:1e09 | awk '{print $1}'); do
  echo "=== $gpu"
  lspci -s "$gpu" -vv | grep -E 'LnkCap:|LnkCap2:|LnkSta:|LnkSta2:|LnkCtl2:'
done
```

У поднятого Gen3-линка будет `LnkSta: Speed 8GT/s (ok), Width x16 (ok)`,
`LnkCtl2: Target Link Speed: 8GT/s` и `EqualizationComplete+
EqualizationPhase1+`.

### Подтверждение от EFI и драйвера

```bash
sudo grep -a -E '\[gen3gates\]|\[gen3fuse\]|UNLOCKED|chainload: our path' \
  /boot/efi/50hx_log.txt | tail -10

sudo dmesg | grep -E 'CMP50_GEN3|CMP50_PCIE|CMP50_GEN2' | tail -40

sudo dmesg | grep -i -E 'AER:|NVRM: Xid' | tail -20
```

Ожидаемые сообщения драйвера: `CMP50_GEN3: FUSE_PASS` (или
`FUSE_ALREADY_CLEAR`), `POLICY_PASS phase=post-booter target_gen=3 CAP=00453d03`,
`EARLY_RETRAIN_DONE`, `ALREADY_ADOPTED` и `ADOPT_PASS ... gen=3`. Успех
userspace-retrain пишется в `cmp50hx-gen3.service` строкой
`PASS, link at 8.0 GT/s PCIe`. На проверенном хосте не было NVRM Xid и AER на
`00:03.0`, `80:02.0`, `80:03.0`; два-три Correctable AER `BadTLP` наблюдались
на постороннем root-порту `0000:00:01.0` и не являются сбоем Gen3-линка.

### Необязательная проверка хоста

На тестовом хосте также используется управляющий скрипт `cmp50hx-pcie` (для
тренировки он не обязателен) с командами `preflight`, `status`, `verify` и
`postboot-check`. Эти команды привязаны к конкретному хосту. Переносимое
доказательство — чтение sysfs / `lspci` и строки PASS сервиса
`cmp50hx-gen3.service`, показанные выше.

## Важные ошибки и отрицательные результаты

- **Не трогай BAR0 GPU до инициализации NVIDIA.** Старый Gen3-сервис, который
  писал policy до загрузки драйвера, вызывал AER и не мог поднять Gen3. EFI
  только снимает fuse-тени и открывает гейты до ОС; policy в ОС пишут драйвер
  и userspace-хелпер после инициализации.
- **Не запускай remove/rescan.** Remove/rescan-хелпер (например, устаревший
  `cmp50hx-gen3-rescan` с тестового хоста, не входящий в репозиторий) или
  любой `echo 1 > /sys/bus/pci/devices/.../remove` с последующим rescan
  ломает состояние GSP/RM. После этого RM `SET_PCIE_SPEED(3)` может
  возвращать `0x40` или `0x56`, и retrain уже не работает.
- **Не пропускай RM `SET_PCIE_SPEED(3)`.** На GSP-RM `610.43.03` он возвращает
  `0x40`, но именно отклонённый запрос взводит Gen3-цель GPU на этой прошивке.
  Только `SET(2)` с последующим root-port retrain на чистой загрузке оставил
  линк на Gen2.
- **Не опускай рабочий Gen3-линк и не жди live-перетренировки.** Пользовательский
  root-port retrain одноразовый на инициализацию драйвера. После того как Gen3
  уже достигнут, RM-даунгрейд до Gen2 и тот же retrain не возвращают Gen3 в
  этой загрузке. Поэтому тренер не трогает уже поднятый Gen3-линк; если
  тренировка при загрузке не удалась, он переходит на Gen2, а следующая
  чистая перезагрузка даёт новую попытку.
- **Статус `0x56` у `RM SET(3)` — проблема конфигурации/реестров.** Проверь
  `NVreg_EnablePCIeGen3=1` и `NVreg_RegistryDwords="RMPcieLinkSpeed=0x5"` в
  опциях modprobe и что загружен патченный модуль.
- **`gpuGen=1` в информации RM — нормально.** Полезные поля — `capGen=3`,
  `max=Gen3` и фактические `LnkSta` speed/width; `gpuGen` на CMP 50HX — поле
  отчётности прошивки.
- **CPU-RM без GSP не работает** в проверенном открытом модуле:
  экспериментальная ветка `cpu-rm-test` падает с
  `RmInitAdapter: osInitNvMapping failed (0x22:0x40:894)`. В этом маршруте она
  не используется.
- **Одних настроек BIOS недостаточно.** После того как root-порты заявили Gen3,
  драйверу всё ещё нужны патч 10, Gen3 EFI, P8, RM priming и userspace-retrain.
  С другой стороны, Gen2-only root-порт нельзя исправить из userspace.

## Файлы, добавленные этим изменением

- `linux-gen3/cmp50hx-gen3-train` — пошаговый тренер;
- `linux-gen3/cmp50hx-rm-pcie.c` — минимальный RM-хелпер `SET_PCIE_SPEED`;
- `linux-gen3/cmp50hx-gen3.service` — systemd-юнит тренера;
- `docs/LINUX-GEN3.md` — английское руководство;
- `docs/LINUX-GEN3.RU.md` — это русское руководство;
- `patches/cmp50hx/10-cmp50-early-gen3-retrain.patch` и изменение `build.sh` —
  патч ядра, сохраняющий Gen3-capability через загрузку GSP (включён в
  `master`).

Управляющая обёртка конкретного хоста `cmp50hx-pcie` намеренно не включена.
Переносимые компоненты для активации Gen3 в Linux лежат в `linux-gen3/`.
