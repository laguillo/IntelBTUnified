# IntelBTUnified

**Un solo kext para el Bluetooth Intel en Hackintosh.** Sustituye a `IntelBluetoothFirmware` + `IntelBTPatcher` + `BlueToolFixup`
(plugin de Lilu + driver de carga de firmware en el mismo bundle). Solo macOS 12 (Monterey) o posterior, Intel/x86_64, OpenCore.

[English](README.md) · **Español**

## Estado

| | |
|---|---|
| Probado | **Intel AX210** (USB `8087:0032`), macOS 26.7 (Tahoe), Core i7‑6700T, OpenCore, Lilu 1.7.3. Carga el firmware, conecta y reproduce audio A2DP (auriculares clásicos). |
| Sin probar | El resto de chips de `devices.txt`, macOS 12 – 25, y dispositivos BLE (el parche de dirección aleatoria solo se nota con BLE). La protección de revalidación (ver abajo) aún no se ha visto actuar: solo se dispara tras muchas horas encendido. El emparejamiento de dispositivos BLE HID nuevos (ratones, teclados) no está cubierto (ver la nota en ForbiddenItlwm). |
| Beta 1.3.0b1 | Firmware más nuevo para el AX210 (ver [Firmware](#firmware)). Probado en la misma máquina solo unas horas: el firmware carga, los auriculares conectan y AirDrop con un iPad funciona en los dos sentidos (con ForbiddenItlwm). |
| Sin confirmar | Los mensajes de kernel de los parches (`ibtp`, `btlfx`): el buffer de `dmesg` los había perdido cuando se miró. |

Úsalo bajo tu responsabilidad: es código de kernel sin firmar. Conserva los kexts originales para poder volver atrás.

## Chips soportados

La lista sale de [`devices.txt`](devices.txt) y es la única fuente de verdad (genera la tabla del driver y las personalidades del `Info.plist`).
IDs de producto con vendor `0x8087`: `0025` `0026` `0029` `0032` `0033` `0035` `0036` `0038` `07dc` `0a2a` `0a2b` `0aa7` `0aaa`.
Un ID que no esté en la tabla se rechaza en vez de tratarse como Gen2 en silencio. Para añadir un chip: una línea en `devices.txt`
(y su firmware en `fw/` si hace falta) y recompilar. En la práctica, solo se ha ejercitado el camino de Gen3 (AX210).

## Firmware

`fw/` contiene los ficheros que el driver sube al chip. Desde la 1.3.0b1, el `ibt-0041-0041.sfi` del AX210 viene de
[linux-firmware](https://gitlab.com/kernel-firmware/linux-firmware) (`BT_Solar_REL82251_23.50.26393.82251`, compilado el 2026-09-23,
commit `52745e5d9b2b`). Hasta la 1.2.0 era la versión de octubre de 2023 que traía IntelBluetoothFirmware. El resto de ficheros son
los que trae IntelBluetoothFirmware (actualizados allí por última vez en febrero de 2024).

El chip conserva su firmware al reiniciar, así que un firmware nuevo solo se carga tras apagar del todo. Para ver cuál está
funcionando:

```sh
system_profiler SPBluetoothDataType | grep "Firmware Version"
```

En un AX210 muestra `v12619` con el firmware de la 1.3.0b1 y `v13719` con el anterior (el número no es una fecha).

## Instalación (OpenCore)

1. Descarga el zip de [Releases](../../releases) (o compílalo, ver abajo): `…-AX210.zip` lleva solo el firmware del AX210/AX211
   (≈0,6 MB); `…-full.zip` lleva todos los firmwares (≈11 MB).
2. Copia `IntelBTUnified.kext` a `EFI/OC/Kexts/`.
3. En `config.plist` → `Kernel → Add`: **quita `IntelBluetoothFirmware`, `IntelBTPatcher` y `BlueToolFixup`** y añade este **después de Lilu**.
   Cargarlos a la vez aplicaría los parches dos veces.
4. Reinicia y comprueba:
   - `ioreg -rc IntelBluetoothFirmware | grep fw_name` → `ibt-0041-0041.sfi` en un AX210 (`(already running)` si el chip conservó el
     firmware tras un reinicio sin cortar la alimentación; es normal, pero entonces un firmware nuevo solo se carga tras apagar
     del todo, ver [Firmware](#firmware)).
   - `system_profiler SPBluetoothDataType` → `State: On`.
   - `ioreg -c IntelBTUnified -r` → el plugin de Lilu está activo (`VersionInfo`).

### Boot-args

| Argumento | Efecto |
|---|---|
| `-ibtoff` | Desactiva el plugin (parches). También valen `-ibtcompatoff` y `-btlfxoff`. |
| `-ibtupatchoff` | Desactiva solo la parte IntelBTPatcher (el hook HCI que envía la dirección BLE aleatoria). Necesario con el `BTLEAdvFixup` de ForbiddenItlwm (ver abajo). |
| `-ibtubluetooloff` | Desactiva solo la parte BlueToolFixup (los parches de `BlueTool`/`bluetoothd` y el desalojo antes del pagein). En macOS 12+ el Bluetooth de terceros no funciona sin esos parches: úsalo solo para diagnóstico o si otro kext los aplica. |
| `-ibtdbg` | Log de depuración (`-ibtcompatdbg`, `-btlfxdbg`). |
| `-ibtbeta` | Permite macOS más nuevo que el máximo declarado (`-ibtcompatbeta`, `-btlfxbeta`). |
| `-btlfxboardid` | Parchea el board‑id en `BlueTool`/`bluetoothd` (macOS 14+). |
| `-btlfxallowanyaddr` | Salta el chequeo de «dirección igual a la del módulo interno» (macOS 12.4+). |
| `-btlfxnvramcheck` | Salta el chequeo de NVRAM del controlador interno (macOS 14 o anterior). |
| `-ibtnoevict` | No desaloja las páginas parcheadas antes de un pagein (ver abajo). Solo para diagnóstico: vuelve el bucle de crashes de `bluetoothd`. |
| `-ibtnorevalidate` | No valida las páginas parcheadas con sus bytes originales (ver abajo). Solo para diagnóstico: deja a `bluetoothd` expuesto a las muertes por «Code Signature Invalid» que se describen abajo. |

### Con ForbiddenItlwm (AirDrop)

El `BTLEAdvFixup.kext` de [ForbiddenItlwm](https://github.com/retropineaple/ForbiddenItlwm) engancha la misma función que la parte
IntelBTPatcher (`IOUSBHostDevice::deviceRequest`), y Lilu entra en pánico si dos plugins enganchan la misma función. Para usar los dos:

- Añade `-ibtupatchoff`: `BTLEAdvFixup` se encarga de lo que hacía esa parte. Añade también los flags del propio ForbiddenItlwm:
  desde ForbiddenItlwm 0.7.0 solo `-btleadv`, porque su conjunto `-itlawdl…` viene activado por defecto; las versiones anteriores
  necesitan el conjunto entero (ver su [BOOT-FLAGS](https://github.com/retropineaple/ForbiddenItlwm/blob/main/docs/BOOT-FLAGS.md)).
- En `Kernel → Add`, pon `IntelBTUnified.kext` antes de `BTLEAdvFixup.kext`. `BTLEAdvFixup` tiene que cargarse después de los
  parches de BlueToolFixup, que aplica este kext.
- Tras reiniciar, `ioreg -l -w0 -d1 | grep '"BTLEAdvHookRouted'` tiene que dar `1`.
- AirDrop además necesita que el Mac esté conectado a una red Wi-Fi (uno de los problemas conocidos de ForbiddenItlwm); Ethernet
  puede seguir siendo la conexión principal. En este Mac, solo con Ethernet, el iPad aparecía pero todos los envíos fallaban
  (`resolveFailure` en el log de `sharingd`).
- Antes de actualizar macOS, arranca una vez sin `-btleadv`. Si aun así la actualización falla, desactiva también `BTLEAdvFixup` y
  añade `-ibtubluetooloff` durante la actualización (la guía de ForbiddenItlwm pide lo mismo con `BlueToolFixup`).
- Usa `BTLEAdvFixup` 0.9.11 (ForbiddenItlwm v0.7.0-beta.2) o 0.9.9 (v0.7.0-beta.1), o la 0.9.8 solo con el boot-arg `keepsyms=1`
  (la 0.9.8 puede dar panic al arrancar sin él). La 0.9.9 puede dar panic al arrancar si otro plugin de Lilu engancha
  `_apfs_vnop_verify` (`-btleadvnoapfs` lo evita a costa de su arreglo de APFS); la 0.9.11 lo corrige
  ([ForbiddenItlwm #121](https://github.com/retropineaple/ForbiddenItlwm/issues/121)). Desde la 0.9.8 también hace la protección de
  revalidación para `bluetoothd` (ver abajo). Su hook corre por fuera del de este kext (carga después en `Kernel → Add`) y le devuelve los
  bytes originales antes de llamarnos, así que los dos deberían convivir; aún no se han probado juntos (en este Mac: `BTLEAdvFixup` 0.9.4).

Probado con un Intel AX210 y macOS 26.7.3 (Tahoe): IntelBTUnified 1.2.0 y 1.3.0b1 con ForbiddenItlwm 0.7.0-beta.1 y BTLEAdvFixup 0.9.4
(boot-args `debug=0x100 keepsyms=1 msgbuf=1048576 -ibtupatchoff -btleadv`). Arranca sin panic y `bluetoothd` sigue en marcha.
Los hooks de `BTLEAdvFixup` están activos, `awdl0` está levantada y el planificador de AirDrop de ForbiddenItlwm está encendido.
Los contadores de este kext se publican (`Evictions` 2 en los primeros minutos) y unos auriculares A2DP conectan. Con la 1.3.0b1,
AirDrop con un iPad funciona en los dos sentidos (un PDF de 1,2 MB en cada sentido, por AWDL). La 1.1.0 se probó
igual con ForbiddenItlwm 0.6.0-beta.4 (y su conjunto `-itlawdl…`). Otro usuario informa de que la 1.1.0 le funciona con un AX210
([#2](https://github.com/laguillo/IntelBTUnified/pull/2#issuecomment-7117792255)). La estabilidad a largo plazo aún no está
confirmada: cada kext esquiva a su manera el bucle de crashes de APFS que se describe más abajo (este desaloja páginas antes del
pagein, `BTLEAdvFixup` engancha `apfs_vnop_verify`), y los dos están activos a la vez. La guía de ForbiddenItlwm solo da soporte a
`IntelBluetoothFirmware` + `BlueToolFixup` + `BTLEAdvFixup`
(ver [ForbiddenItlwm #139](https://github.com/retropineaple/ForbiddenItlwm/issues/139)).

Nota sobre el emparejamiento BLE: el `INSTALL.md` de ForbiddenItlwm dice que IntelBTPatcher/IntelBTUnified trae el arreglo para emparejar
ratones y teclados BLE nuevos en Tahoe. **Este kext no lo tiene** (el IntelBTPatcher 2.5.0 de upstream tampoco). Con `BTLEAdvFixup` +
`-ibtupatchoff` ese arreglo lo pone `BTLEAdvFixup`; sin `BTLEAdvFixup`, un ratón o teclado BLE nuevo podría no terminar de emparejarse
en Tahoe ([OpenIntelWireless/IntelBluetoothFirmware#514](https://github.com/OpenIntelWireless/IntelBluetoothFirmware/issues/514)).

### Ver los logs del kernel

Los mensajes del kext no salen en `log show`; solo en `sudo dmesg`. El buffer por defecto (128 KB) se llena enseguida; añade el
boot-arg `msgbuf=1048576`. Busca `ibt`, `ibtp`, `btlfx` e `IntelFirmware`. La línea `start (IntelBTPatcher=1 BlueToolFixup=1)`
indica qué partes están activas. Deberías ver `ibtp: routed __ZN15IOUSBHostDevice13deviceRequest…` (salvo con `-ibtupatchoff`)
y líneas `btlfx: patched /usr/sbin/bluetoothd: …` (salvo con `-ibtubluetooloff`).

Las protecciones también llevan contadores en el servicio de registro del plugin, para comprobarlas sin `sudo dmesg`:

```sh
ioreg -rc IntelBTUnified | grep -E '"(PatchedPages|Evictions|Revalidations|RevalidationFailures)"'
```

`PatchedPages` es el número de páginas parcheadas registradas; `Evictions`, las páginas desalojadas antes de un pagein; `Revalidations`,
las páginas validadas otra vez con los parches puestos y comprobadas con sus bytes originales; `RevalidationFailures`, las que aun así
no pasaron la validación. Se actualizan cuando cambian, así que pueden no aparecer hasta el primer evento.

## Compilar

Solo hacen falta las **Command Line Tools** (sin Xcode), `git`, `python3` y `make`.

```sh
make deps                          # clona MacKernelSDK y Lilu (commits fijados en el Makefile) en deps/
make FW="ibt-0041-*"               # solo firmware AX210/AX211 → build/IntelBTUnified.kext
make clean; make                   # todos los firmwares
make DEBUG=1                       # con DBGLOG
make dist                          # genera dist/IntelBTUnified-<versión>-{AX210,full}.zip
```

Haz `make clean` al cambiar `FW`. Para elegir otro firmware, `FW` acepta patrones glob separados por espacios
(`ls fw/` muestra los ficheros; el nombre `ibt-XXXX-YYYY` sale del log: `Found device firmware …`).

## Qué cambia respecto a los originales

- **Parche HCI (IntelBTPatcher):** solo actúa sobre comandos HCI de controladores Intel de `devices.txt` (antes inspeccionaba las
  peticiones de *cualquier* dispositivo USB); la dirección aleatoria BLE se genera por arranque (antes era una constante igual en todas
  las máquinas); se validan longitudes (underflow en `wLength - 3`); estado atómico; sin fuga del descriptor; eliminado el soporte de macOS ≤ 11. El comando HCI extra (dirección aleatoria) ahora espera como máximo 1 s aunque la petición original
  no tuviera límite.
- **Parches de `bluetoothd`/`BlueTool` (BlueToolFixup):** los mismos, y cada uno deja una línea en el log la primera vez que se aplica,
  de modo que un patrón que deje de coincidir tras actualizar macOS se nota en lugar de fallar en silencio.
- **Bucle de crashes de `bluetoothd` (el Bluetooth se enciende y apaga solo):** los parches se escriben en la caché de páginas del
  archivo, y `bluetoothd`/`BlueTool` están comprimidos en el volumen de sistema sellado en bloques de 64 KB cuyo hash APFS comprueba
  en cada pagein. Con una página parcheada en memoria y una vecina del mismo bloque desalojada, el pagein falla
  (`compressed data hash mismatch`), `bluetoothd` muere con `SIGBUS` y launchd lo reinicia una y otra vez. El BlueToolFixup original
  tiene el mismo problema. Ahora el kext engancha `vnode_pagein` y antes desaloja las páginas parcheadas del bloque; se vuelven a leer
  y a parchear cuando se usan.
- **«Code Signature Invalid» en `bluetoothd` (nuevo, no reproducido aquí):** macOS puede volver a validar la firma de una página de
  `bluetoothd` que sigue en memoria con los parches puestos; los bytes no cuadran con la firma y macOS mata a `bluetoothd` con
  «Code Signature Invalid» (Invalid Page), una y otra vez. Pasa tras muchas horas encendido. Lo encontró ForbiddenItlwm
  ([#62](https://github.com/retropineaple/ForbiddenItlwm/issues/62)): en los informes de un usuario, 5 de 20 muertes eran en páginas de
  BlueToolFixup, que son los mismos parches que aplica este kext; `BTLEAdvFixup` lo arregló en 0.9.8. Ahora el kext guarda los bytes
  originales de cada página parcheada de `BlueTool`/`bluetoothd`; si una página registrada llega a validarse con exactamente los bytes
  parcheados, se valida con sus bytes originales y después se vuelve a parchear. Es un problema distinto del bucle de `SIGBUS` de APFS
  de arriba (que se arregla desalojando páginas antes del pagein) y las dos protecciones se complementan. `-ibtnorevalidate`
  desactiva solo esta.
- **Driver de firmware:** fuga de un `IOMemoryDescriptor` en cada escritura bulk correcta; caminos de error de `start()` (PMstop, cierre
  del dispositivo, `stop(this)` incorrecto); referencia perdida en `fw_name`; generación del chip según `devices.txt`; el tamaño del
  firmware descomprimido se guarda al empaquetar en vez de suponer 4×; se quita el `_start`/`_stop` propio, que pisaba los de `libkmod`.
- **Empaquetado:** un solo bundle y un solo `Info.plist` generado; compilación reproducible sin Xcode.

## Estructura

```
devices.txt           tabla de chips (fuente de verdad)
src/IntelBTUnified.cpp  plugin de Lilu: parche HCI + parches de bluetoothd/BlueTool
src/driver/           driver IOKit y protocolo Intel (Gen1/2/3), derivado de IntelBluetoothFirmware
fw/                   firmwares .sfi/.ddc (Linux linux-firmware, licencia en licenses/)
scripts/              generadores de Devices.h, Info.plist, FwBinary.cpp y kmod_info
Makefile              compilación con clang + MacKernelSDK + cabeceras de Lilu
```

## Créditos y licencia

- [IntelBluetoothFirmware / IntelBTPatcher](https://github.com/OpenIntelWireless/IntelBluetoothFirmware) — zxystd y OpenIntelWireless (GPL‑3.0).
- [BlueToolFixup](https://github.com/acidanthera/BrcmPatchRAM) — Dhinak G y acidanthera.
- [Lilu](https://github.com/acidanthera/Lilu) y [MacKernelSDK](https://github.com/acidanthera/MacKernelSDK) — acidanthera.
- Firmwares Intel: redistribuibles bajo [`licenses/iwlwifi-firmware.txt`](licenses/iwlwifi-firmware.txt); el del AX210, que viene
  de linux-firmware, bajo [`licenses/LICENCE.ibt_firmware`](licenses/LICENCE.ibt_firmware), con los mismos términos.

Este proyecto se distribuye bajo **GPL‑3.0‑only** ([`LICENSE`](LICENSE)), heredada de los proyectos originales.
Cada fichero fuente conserva su cabecera de autoría original.
