//
//  IntelBTUnified.cpp
//
//  Plugin de Lilu que junta en un solo kext:
//    - IntelBTPatcher (zxystd, OpenIntelWireless): direccion aleatoria BLE para controladores Intel.
//    - BlueToolFixup (Dhinak G / acidanthera): parches de BlueTool y bluetoothd en memoria.
//  El driver que carga el firmware (IntelBluetoothFirmware) vive en el mismo bundle.
//
//  Solo macOS 12 (Monterey) o posterior: los parches de macOS 11 y anteriores se han eliminado.
//
//  SPDX-License-Identifier: GPL-3.0-only
//

#include <Headers/plugin_start.hpp>
#include <Headers/kern_api.hpp>
#include <Headers/kern_user.hpp>
#include <Headers/kern_util.hpp>
#include <Headers/kern_version.hpp>
#include <Headers/kern_devinfo.hpp>

#include <IOKit/IOBufferMemoryDescriptor.h>
#include <IOKit/usb/IOUSBHostDevice.h>
#include <sys/random.h>
#include <sys/ubc.h>
#include <kern/thread_call.h>

#include "Devices.h"

#define MODULE_IBTP  "ibtp"
#define MODULE_BTLFX "btlfx"

#pragma mark - Intel HCI: direccion aleatoria (antes IntelBTPatcher)

#define INTEL_VENDOR_ID             0x8087
#define HCI_OP_RESET                0x0c03
#define HCI_OP_LE_SET_SCAN_PARAM    0x200B
#define HCI_OP_LE_SET_RANDOM_ADDR   0x2005
#define HCI_CMD_HDR_SIZE            3
#define MAX_HCI_BUF_LEN             255

typedef struct __attribute__((packed)) {
    uint16_t opcode;
    uint8_t  len;
    uint8_t  data[];
} HciCommandHdr;

static mach_vm_address_t oldHostDeviceRequest {};

// El original usaba una direccion constante igual para todo el mundo. Ahora se genera
// una por arranque. Una direccion estatica aleatoria BLE exige los dos bits altos a 1.
static uint8_t randomAddrCmd[HCI_CMD_HDR_SIZE + 6];
// 1 = ya enviada tras el ultimo HCI_Reset. Se toca desde un hook que puede ejecutarse en paralelo.
static int randomAddrSent = 0;

static void makeRandomAddressCommand() {
    uint8_t addr[6];
    bool allZero, allOne;
    do {
        read_random(addr, sizeof(addr));
        addr[5] |= 0xC0;
        // La parte aleatoria (46 bits) no puede ser todo ceros ni todo unos.
        allZero = (addr[0] | addr[1] | addr[2] | addr[3] | addr[4]) == 0 && (addr[5] & 0x3F) == 0;
        allOne  = (addr[0] & addr[1] & addr[2] & addr[3] & addr[4]) == 0xFF && (addr[5] & 0x3F) == 0x3F;
    } while (allZero || allOne);
    randomAddrCmd[0] = HCI_OP_LE_SET_RANDOM_ADDR & 0xFF;
    randomAddrCmd[1] = HCI_OP_LE_SET_RANDOM_ADDR >> 8;
    randomAddrCmd[2] = 6;
    memcpy(&randomAddrCmd[HCI_CMD_HDR_SIZE], addr, sizeof(addr));
}

static bool isIntelBluetooth(IOUSBHostDevice *dev) {
    auto desc = dev ? dev->getDeviceDescriptor() : nullptr;
    if (!desc || USBToHost16(desc->idVendor) != INTEL_VENDOR_ID)
        return false;
    uint16_t pid = USBToHost16(desc->idProduct);
    for (const IbtDevice &d : kIbtDevices)
        if (d.pid == pid)
            return true;
    return false;
}

static IOReturn newHostDeviceRequest(void *that, IOService *provider, StandardUSB::DeviceRequest &request, void *data, IOMemoryDescriptor *descriptor, unsigned int &length, IOUSBHostCompletion *completion, unsigned int timeout);

// La peticion es sincrona: con timeout 0 (sin limite) un controlador colgado bloquearia el hilo
// que esta enviando el scan. El comando extra nunca espera mas de esto.
static constexpr unsigned int kExtraTimeoutMS = 1000;

static void sendRandomAddress(void *that, IOService *provider, unsigned int timeout) {
    StandardUSB::DeviceRequest req {};
    req.bmRequestType = makeDeviceRequestbmRequestType(kRequestDirectionOut, kRequestTypeClass, kRequestRecipientInterface);
    req.bRequest = 0xE0;
    req.wValue = 0;
    req.wIndex = 0;
    req.wLength = sizeof(randomAddrCmd);
    unsigned int len = sizeof(randomAddrCmd);

    IOReturn ret = kIOReturnNoMemory;
    auto desc = IOBufferMemoryDescriptor::withBytes(randomAddrCmd, sizeof(randomAddrCmd), kIODirectionOut);
    if (desc) {
        ret = desc->prepare(kIODirectionOut);
        if (ret == kIOReturnSuccess) {
            ret = FunctionCast(newHostDeviceRequest, oldHostDeviceRequest)(that, provider, req, nullptr, desc, len, nullptr,
                                                                                   (timeout == 0 || timeout > kExtraTimeoutMS) ? kExtraTimeoutMS : timeout);
            desc->complete(kIODirectionOut);
        }
        desc->release();
    }
    SYSLOG(MODULE_IBTP, "[PATCH] Sending random address HCI: 0x%x", ret);
    if (ret != kIOReturnSuccess)
        __atomic_store_n(&randomAddrSent, 0, __ATOMIC_SEQ_CST);  // reintentar en el siguiente scan
}

static IOReturn newHostDeviceRequest(void *that, IOService *provider, StandardUSB::DeviceRequest &request, void *data, IOMemoryDescriptor *descriptor, unsigned int &length, IOUSBHostCompletion *completion, unsigned int timeout) {
    // Antes se inspeccionaba cualquier peticion de cualquier dispositivo USB. Ahora solo comandos
    // HCI (clase, host->dispositivo, bRequest 0) de un controlador Bluetooth Intel conocido.
    auto dev = OSDynamicCast(IOUSBHostDevice, reinterpret_cast<OSObject *>(that));
    if (dev && request.wLength >= HCI_CMD_HDR_SIZE && request.bRequest == 0 &&
        (request.bmRequestType & kDeviceRequestDirectionMask) == (kRequestDirectionOut << kDeviceRequestDirectionPhase) &&
        (request.bmRequestType & kDeviceRequestTypeMask) == (kRequestTypeClass << kDeviceRequestTypePhase) &&
        isIntelBluetooth(dev)) {
        uint8_t hciBuf[MAX_HCI_BUF_LEN] = {};
        const HciCommandHdr *hdr = nullptr;
        if (data != nullptr) {
            hdr = static_cast<const HciCommandHdr *>(data);
        } else if (descriptor != nullptr && descriptor->getLength() >= HCI_CMD_HDR_SIZE) {
            // En Sequoia+ el descriptor llega sin preparar y no se puede leer directamente.
            bool prepared = getKernelVersion() < KernelVersion::Sequoia || descriptor->prepare(kIODirectionOut) == kIOReturnSuccess;
            if (prepared) {
                descriptor->readBytes(0, hciBuf, min(descriptor->getLength(), (IOByteCount)MAX_HCI_BUF_LEN));
                if (getKernelVersion() >= KernelVersion::Sequoia)
                    descriptor->complete(kIODirectionOut);
                hdr = reinterpret_cast<const HciCommandHdr *>(hciBuf);
            }
        }
        if (hdr) {
            if (hdr->opcode == HCI_OP_RESET) {
                // Tras un reset hay que volver a enviar la direccion.
                __atomic_store_n(&randomAddrSent, 0, __ATOMIC_SEQ_CST);
            } else if (hdr->opcode == HCI_OP_LE_SET_SCAN_PARAM) {
                if (__atomic_exchange_n(&randomAddrSent, 1, __ATOMIC_SEQ_CST) == 0)
                    sendRandomAddress(that, provider, timeout);
            }
            DBGLOG(MODULE_IBTP, "opcode: 0x%04x len: %u wLength: %u async: %d", hdr->opcode, hdr->len, request.wLength, completion != nullptr);
        }
    }
    return FunctionCast(newHostDeviceRequest, oldHostDeviceRequest)(that, provider, request, data, descriptor, length, completion, timeout);
}

static const char *kextIOUSBHostPath[] { "/System/Library/Extensions/IOUSBHostFamily.kext/Contents/MacOS/IOUSBHostFamily" };

static KernelPatcher::KextInfo kextIOUSBHost {
    "com.apple.iokit.IOUSBHostFamily",
    kextIOUSBHostPath,
    1,
    {true, true},
    {},
    KernelPatcher::KextInfo::Unloaded
};

static void processUSBHost(KernelPatcher &patcher, size_t index, mach_vm_address_t address, size_t size) {
    if (kextIOUSBHost.loadIndex != index)
        return;
    makeRandomAddressCommand();
    KernelPatcher::RouteRequest request {
        "__ZN15IOUSBHostDevice13deviceRequestEP9IOServiceRN11StandardUSB13DeviceRequestEPvP18IOMemoryDescriptorRjP19IOUSBHostCompletionj",
        newHostDeviceRequest,
        oldHostDeviceRequest
    };
    patcher.routeMultiple(index, &request, 1, address, size);
    if (patcher.getError() == KernelPatcher::Error::NoError) {
        SYSLOG(MODULE_IBTP, "routed %s", request.symbol);
    } else {
        SYSLOG(MODULE_IBTP, "failed to resolve %s, error = %d", request.symbol, patcher.getError());
        patcher.clearError();
    }
}

#pragma mark - BlueTool / bluetoothd (antes BlueToolFixup)

static const uint8_t kSkipUpdateFilePathOriginal[] = "/etc/bluetool/SkipBluetoothAutomaticFirmwareUpdate";
static const uint8_t kSkipUpdateFilePathPatched[]  = "/System/Library/CoreServices/boot.efi";

// Workaround 12.4 Beta 3+: macOS puede detectar el chipset dos veces (interno y dongle externo):
// 'ERROR -- Third Party Dongle has the same address as the internal module'
static const uint8_t kSkipAddressCheckOriginal[] = {
    0x48, 0x89, 0xF3,             // mov    rbx, rsi
    0xE8, 0x00, 0x00, 0x00, 0x00, // call   <somewhere>
    0x85, 0xC0,                   // test   eax, eax
    0x74, 0x1D,                   // je
};
static const uint8_t kSkipAddressCheckPatched[] = {
    0x48, 0x89, 0xF3,
    0xE8, 0x00, 0x00, 0x00, 0x00,
    0x85, 0xC0,
    0x72, 0x1D,                   // jb short
};
static const uint8_t kSkipAddressCheckMask[] = {
    0xFF, 0xFF, 0xFF,
    0xFF, 0x00, 0x00, 0x00, 0x00,
    0xFF, 0xFF,
    0xFF, 0xFF,
};

static const uint8_t kVendorCheckOriginal[] = { 0x81, 0xFA, 0x5C, 0x0A, 0x00, 0x00, 0x74 };  // cmp edx, BRCM; je
static const uint8_t kVendorCheckPatched[]  = { 0x81, 0xFA, 0x5C, 0x0A, 0x00, 0x00, 0xEB };  // jmp

// El chequeo de rango de chipset no considera valido el 0 "THIRD_PARTY_DONGLE": sin esto el
// Bluetooth no vuelve a encenderse tras el primer ciclo de energia (acidanthera/BrcmPatchRAM#18).
static const uint8_t kBadChipsetCheckOriginal[] = { 0x81, 0xF9, 0xCF, 0x07, 0x00, 0x00, 0x72 };  // jb
static const uint8_t kBadChipsetCheckPatched[]  = { 0x81, 0xF9, 0xCF, 0x07, 0x00, 0x00, 0xEB };  // jmp

static const uint8_t kBadChipsetCheckOriginal13_3[] = { 0x81, 0xF9, 0x9E, 0x0F, 0x00, 0x00, 0x77, 0x1A };
static const uint8_t kBadChipsetCheckPatched13_3[]  = { 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90 };

static const uint8_t kBadChipsetCheckOriginal15_4[] = { 0x81, 0xF9, 0x6F, 0x17, 0x00, 0x00, 0x77, 0x30 };
static const uint8_t kBadChipsetCheckPatched15_4[]  = { 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90 };

static const uint8_t kSkipInternalControllerNVRAMCheck13_3[] = {
    0x41, 0x80, 0x00, 0x01, // xor     r15b, 1
    0x75, 0x00,             // jnz     short
    0x84, 0xDB,             // test    bl, bl
    0x75, 0x00              // jnz     short
};
static const uint8_t kSkipInternalControllerNVRAMCheckMask13_3[] = {
    0xFF, 0xFF, 0x00, 0xFF,
    0xFF, 0x00,
    0xFF, 0xFF,
    0xFF, 0x00
};
static const uint8_t kSkipInternalControllerNVRAMCheckPatched13_3[] = {
    0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90
};

// Opt-in (-btlfxa2dpcheck): los auriculares Apple con W1/H1/H2 (AirPods, Beats) conectan pero no dan
// sonido porque un controlador Intel falla el HCI_Read_Clock y bluetoothd aborta el A2DP en la
// reconexion Fast-Connect (OpenIntelWireless/IntelBluetoothFirmware#462). Se fuerza la rama de exito.
// Portado de acidanthera/BrcmPatchRAM 9fa6e54d85 (PR #38). La mascara tambien en el reemplazo, para
// conservar el desplazamiento rip-relativo del lea.
// macOS 14+: "test r14d, r14d; je" -> "xor r14d, r14d; jmp"
static const uint8_t kFastConnectA2DPGateOriginal14_0[] =
{
    0x45, 0x85, 0xF6,
    0x74, 0x25,
    0x48, 0x8D, 0x05, 0x00, 0x00, 0x00, 0x00,
    0x48, 0x8B, 0x18
};

static const uint8_t kFastConnectA2DPGatePatched14_0[] =
{
    0x45, 0x31, 0xF6,
    0xEB, 0x25,
    0x48, 0x8D, 0x05, 0x00, 0x00, 0x00, 0x00,
    0x48, 0x8B, 0x18
};

static const uint8_t kFastConnectA2DPGateMask14_0[] =
{
    0xFF, 0xFF, 0xFF,
    0xFF, 0xFF,
    0xFF, 0xFF, 0xFF, 0x00, 0x00, 0x00, 0x00,
    0xFF, 0xFF, 0xFF
};

// macOS 12/13: "test ebx, ebx; je" -> "xor ebx, ebx; jmp"
static const uint8_t kFastConnectA2DPGateOriginal12_0[] =
{
    0x85, 0xDB,
    0x74, 0x25,
    0x48, 0x8D, 0x05, 0x00, 0x00, 0x00, 0x00,
    0x48, 0x8B, 0x18
};

static const uint8_t kFastConnectA2DPGatePatched12_0[] =
{
    0x31, 0xDB,
    0xEB, 0x25,
    0x48, 0x8D, 0x05, 0x00, 0x00, 0x00, 0x00,
    0x48, 0x8B, 0x18
};

static const uint8_t kFastConnectA2DPGateMask12_0[] =
{
    0xFF, 0xFF,
    0xFF, 0xFF,
    0xFF, 0xFF, 0xFF, 0x00, 0x00, 0x00, 0x00,
    0xFF, 0xFF, 0xFF
};

static bool shouldPatchBoardId = false;
static bool shouldPatchAddress = false;
static bool shouldPatchNvramCheck = false;
static bool shouldPatchA2DPCheck = false;

static constexpr size_t kBoardIdSize = sizeof("Mac-F60DEB81FF30ACF6");
static constexpr size_t kBoardIdSizeLegacy = sizeof("Mac-F22586C8");

static const char boardIdsWithUSBBluetooth[][kBoardIdSize] = {
    "Mac-F60DEB81FF30ACF6", "Mac-9F18E312C5C2BF0B", "Mac-937CB26E2E02BB01", "Mac-E43C1C25D4880AD6",
    "Mac-06F11FD93F0323C5", "Mac-06F11F11946D27C5", "Mac-A369DDC4E67F1C45", "Mac-FFE5EF870D7BA81A",
    "Mac-DB15BD556843C820", "Mac-B809C3757DA9BB8D", "Mac-65CE76090165799A", "Mac-4B682C642B45593E",
    "Mac-77F17D7DA9285301", "Mac-BE088AF8C5EB4FA2"
};

static mach_vm_address_t orig_cs_validate {};

// Cada parche deja constancia la primera vez que se aplica. Si tras una actualizacion de macOS
// un patron deja de coincidir, el parche desaparece del log en vez de fallar en silencio.
enum PatchId : uint32_t {
    PatchSkipUpdate  = 1u << 0,
    PatchBlueToolBid = 1u << 1,
    PatchVendor      = 1u << 2,
    PatchChipset     = 1u << 3,
    PatchChipset13   = 1u << 4,
    PatchChipset15   = 1u << 5,
    PatchNvram       = 1u << 6,
    PatchBtdBid      = 1u << 7,
    PatchAddress     = 1u << 8,
    PatchA2DP14      = 1u << 9,
    PatchA2DP12      = 1u << 10,
};
static uint32_t appliedPatches = 0;

static inline void notePatch(PatchId id, const char *name, const char *path) {
    if ((__atomic_fetch_or(&appliedPatches, (uint32_t)id, __ATOMIC_RELAXED) & id) == 0)
        SYSLOG(MODULE_BTLFX, "patched %s: %s", path, name);
}

static inline bool searchAndPatch(PatchId id, const char *name, const void *haystack, size_t haystackSize, const char *path, const void *needle, size_t findSize, const void *patch, size_t replaceSize) {
    if (!KernelPatcher::findAndReplace(const_cast<void *>(haystack), haystackSize, needle, findSize, patch, replaceSize))
        return false;
    notePatch(id, name, path);
    return true;
}

template <size_t findSize, size_t replaceSize>
static inline bool searchAndPatch(PatchId id, const char *name, const void *haystack, size_t haystackSize, const char *path, const uint8_t (&needle)[findSize], const uint8_t (&patch)[replaceSize]) {
    return searchAndPatch(id, name, haystack, haystackSize, path, needle, findSize, patch, replaceSize);
}

// patchMask nullptr: se escriben los replaceSize bytes enteros. Con mascara solo cambian los bits que
// marca; los bytes comodin (p. ej. el desplazamiento de un call) quedan como estaban.
static inline bool searchAndPatchWithMask(PatchId id, const char *name, const void *haystack, size_t haystackSize, const char *path, const void *needle, size_t findSize, const void *findMask, size_t findMaskSize, const void *patch, size_t replaceSize, const void *patchMask, size_t patchMaskSize) {
    if (!KernelPatcher::findAndReplaceWithMask(const_cast<void *>(haystack), haystackSize, needle, findSize, findMask, findMaskSize, patch, replaceSize, patchMask, patchMaskSize))
        return false;
    notePatch(id, name, path);
    return true;
}

#pragma mark - Paginas parcheadas y bloques comprimidos de APFS

// Los parches se escriben en la pagina de la cache del archivo (UBC), no en una copia privada del
// proceso. BlueTool y bluetoothd estan comprimidos en el volumen de sistema sellado, en bloques de
// 64 KB, y APFS verifica el hash de un bloque cuando carga cualquier pagina suya. Si la pagina
// parcheada sigue en memoria y una vecina del mismo bloque fue desalojada, APFS ve un bloque que no
// cuadra con el hash ("compressed data hash mismatch"): la carga falla, bluetoothd muere con SIGBUS
// y launchd lo reinicia en bucle (el Bluetooth se enciende y apaga solo) hasta que la pagina
// parcheada tambien sale de memoria. Visto en macOS 26.7.2 y 26.7.3; afecta igual a BlueToolFixup.
//
// Remedio 1 (desalojo): antes de cada pagein de esos binarios se desalojan las paginas parcheadas
// del mismo bloque. APFS lee entonces el bloque original, y la pagina parcheada, cuando se vuelva a
// usar, se carga de nuevo y pasa otra vez por cs_validate_page, que la vuelve a parchear.
//
// Problema 2 (revalidacion, ForbiddenItlwm #62): macOS tambien puede volver a validar una pagina
// que sigue en memoria con los parches puestos. Validar esos bytes contra la firma no cuadra, la
// pagina queda marcada como tainted y el sistema mata a bluetoothd ("Code Signature Invalid").
//
// Remedio 2 (revalidacion): de cada pagina parcheada se guardan los bytes originales y los
// parcheados. Si llega a validacion una pagina registrada cuyo contenido es exactamente el
// parcheado, se le devuelven los bytes originales, se valida y despues el paso normal de parches la
// vuelve a parchear (los patrones originales estan otra vez). Se hace con un lock que se mantiene
// durante la validacion, por eso es un mutex y no un spinlock.

static constexpr off_t kCompressionChunk = 0x10000;
static constexpr size_t kMaxPatchedPages = 32;

struct PatchedPage {
    vnode_t vp;
    uint32_t vid;
    off_t offset;
    uint8_t *original;  // bytes antes de que ningun hook de la cadena la tocara
    uint8_t *patched;   // bytes tal como los dejaron nuestros parches
};

static PatchedPage patchedPages[kMaxPatchedPages];
static size_t patchedPageCount = 0;
static size_t patchedPageNext = 0;
static IOLock *patchedPagesLock = nullptr;  // nullptr = tabla inactiva
static uint8_t *patchedPagesBlock = nullptr;
static constexpr size_t kPatchedPagesBlockSize = kMaxPatchedPages * 2 * PAGE_SIZE + PAGE_SIZE;
static uint8_t *scratchPage = nullptr;      // ultimo PAGE_SIZE del bloque, compartido (se usa con el lock)
static bool evictEnabled = false;
static bool revalidateEnabled = false;
static bool evictionLogged = false;
static bool revalidationLogged = false;

// Contadores publicados en el registro (solo desde publishCall, nunca desde los hooks).
static uint32_t evictionCount = 0;
static uint32_t revalidationCount = 0;
static uint32_t revalidationFailureCount = 0;
static thread_call_t publishCall = nullptr;

using t_ubc_msync = errno_t (*)(vnode_t, off_t, off_t, off_t *, int);
using t_vnode_vid = uint32_t (*)(vnode_t);
static t_ubc_msync ubcMsync = nullptr;
static t_vnode_vid vnodeVid = nullptr;
static mach_vm_address_t orig_vnode_pagein {};

static void publishCounters(thread_call_param_t, thread_call_param_t) {
    auto self = ADDPR(selfInstance);
    if (self == nullptr)
        return;
    self->setProperty("PatchedPages", (unsigned long long)__atomic_load_n(&patchedPageCount, __ATOMIC_RELAXED), 32);
    self->setProperty("Evictions", (unsigned long long)__atomic_load_n(&evictionCount, __ATOMIC_RELAXED), 32);
    self->setProperty("Revalidations", (unsigned long long)__atomic_load_n(&revalidationCount, __ATOMIC_RELAXED), 32);
    self->setProperty("RevalidationFailures", (unsigned long long)__atomic_load_n(&revalidationFailureCount, __ATOMIC_RELAXED), 32);
}

static void releasePatchedTable() {
    if (patchedPagesLock != nullptr) {
        IOLockFree(patchedPagesLock);
        patchedPagesLock = nullptr;
    }
    if (patchedPagesBlock != nullptr) {
        IOFree(patchedPagesBlock, kPatchedPagesBlockSize);
        patchedPagesBlock = nullptr;
        scratchPage = nullptr;
    }
    if (publishCall != nullptr) {
        thread_call_free(publishCall);
        publishCall = nullptr;
    }
}

// Con patchedPagesLock cogido. Devuelve true si la entrada es nueva o sustituye a otra.
static bool rememberPatchedPage(vnode_t vp, uint32_t vid, off_t offset, const uint8_t *original, const uint8_t *patched) {
    size_t count = __atomic_load_n(&patchedPageCount, __ATOMIC_RELAXED);
    size_t slot = count;
    for (size_t i = 0; i < count; i++) {
        if (patchedPages[i].vp == vp && patchedPages[i].offset == offset) {
            slot = i;
            break;
        }
    }
    bool fresh = false;
    if (slot == count) {
        fresh = true;
        if (count < kMaxPatchedPages) {
            __atomic_store_n(&patchedPageCount, count + 1, __ATOMIC_RELEASE);
        } else {
            slot = patchedPageNext;
            patchedPageNext = (patchedPageNext + 1) % kMaxPatchedPages;
        }
    }
    patchedPages[slot].vid = vid;
    patchedPages[slot].offset = offset;
    memcpy(patchedPages[slot].original, original, PAGE_SIZE);
    memcpy(patchedPages[slot].patched, patched, PAGE_SIZE);
    __atomic_store_n(&patchedPages[slot].vp, vp, __ATOMIC_RELEASE);
    return fresh;
}

// Llamado al principio de cada vnode_pagein del sistema: tiene que ser barato cuando el vnode no es
// uno de los parcheados (solo comparaciones de punteros, sin lock).
static void evictPatchedNeighbours(vnode_t vp, off_t start, off_t size) {
    size_t count = __atomic_load_n(&patchedPageCount, __ATOMIC_ACQUIRE);
    bool known = false;
    for (size_t i = 0; i < count && !known; i++)
        known = __atomic_load_n(&patchedPages[i].vp, __ATOMIC_RELAXED) == vp;
    if (!known)
        return;

    off_t end = start + size;
    off_t chunkStart = start & ~(kCompressionChunk - 1);
    off_t chunkEnd = (end + kCompressionChunk - 1) & ~(kCompressionChunk - 1);
    uint32_t vid = vnodeVid(vp);
    off_t victims[kMaxPatchedPages];
    size_t victimCount = 0;

    // ubc_msync nunca se llama con el lock cogido: se copian las victimas, se suelta y se desaloja.
    IOLockLock(patchedPagesLock);
    for (size_t i = 0; i < patchedPageCount; i++) {
        auto &page = patchedPages[i];
        // Las paginas del propio rango estan ausentes (son las que se cargan) y alguna esta marcada
        // como ocupada por este mismo fallo de pagina: no se tocan.
        if (page.vp == vp && page.vid == vid && page.offset >= chunkStart && page.offset < chunkEnd &&
            (page.offset < start || page.offset >= end))
            victims[victimCount++] = page.offset;
    }
    IOLockUnlock(patchedPagesLock);

    for (size_t i = 0; i < victimCount; i++) {
        errno_t err = ubcMsync(vp, victims[i], victims[i] + PAGE_SIZE, nullptr, UBC_INVALIDATE);
        __atomic_fetch_add(&evictionCount, 1, __ATOMIC_RELAXED);
        if (!__atomic_exchange_n(&evictionLogged, true, __ATOMIC_RELAXED))
            SYSLOG(MODULE_BTLFX, "evicting patched page 0x%llx before pagein 0x%llx+0x%llx (err %d); further evictions are not logged",
                   (unsigned long long)victims[i], (unsigned long long)start, (unsigned long long)size, err);
        DBGLOG(MODULE_BTLFX, "evicted patched page 0x%llx before pagein 0x%llx+0x%llx (err %d)",
               (unsigned long long)victims[i], (unsigned long long)start, (unsigned long long)size, err);
    }
    if (victimCount != 0 && publishCall != nullptr)
        thread_call_enter(publishCall);
}

static int patched_vnode_pagein(vnode_t vp, upl_t upl, upl_offset_t upl_offset, vm_object_offset_t f_offset, upl_size_t size, int flags, int *errorp) {
    if (__atomic_load_n(&patchedPageCount, __ATOMIC_RELAXED) != 0)
        evictPatchedNeighbours(vp, (off_t)f_offset, (off_t)size);
    return FunctionCast(patched_vnode_pagein, orig_vnode_pagein)(vp, upl, upl_offset, f_offset, size, flags, errorp);
}

// Aplica los parches de BlueTool (blueTool) o bluetoothd; devuelve si alguno coincidio.
static bool applyPatches(bool blueTool, const void *data, const char *path) {
    bool patched = false;
    if (blueTool) {
        patched |= searchAndPatch(PatchSkipUpdate, "skip firmware auto-update", data, PAGE_SIZE, path, kSkipUpdateFilePathOriginal, kSkipUpdateFilePathPatched);
        if (shouldPatchBoardId)
            patched |= searchAndPatch(PatchBlueToolBid, "board-id", data, PAGE_SIZE, path, boardIdsWithUSBBluetooth[0], kBoardIdSize, BaseDeviceInfo::get().boardIdentifier, kBoardIdSize);
    } else {
        patched |= searchAndPatch(PatchVendor, "vendor check", data, PAGE_SIZE, path, kVendorCheckOriginal, kVendorCheckPatched);
        patched |= searchAndPatch(PatchChipset, "chipset range check", data, PAGE_SIZE, path, kBadChipsetCheckOriginal, kBadChipsetCheckPatched);
        if (getKernelVersion() >= KernelVersion::Ventura && getKernelVersion() < KernelVersion::Sequoia)
            patched |= searchAndPatch(PatchChipset13, "chipset range check (13.3)", data, PAGE_SIZE, path, kBadChipsetCheckOriginal13_3, kBadChipsetCheckPatched13_3);
        if (getKernelVersion() >= KernelVersion::Sequoia)
            patched |= searchAndPatch(PatchChipset15, "chipset range check (15.4)", data, PAGE_SIZE, path, kBadChipsetCheckOriginal15_4, kBadChipsetCheckPatched15_4);
        if (shouldPatchNvramCheck)
            patched |= searchAndPatchWithMask(PatchNvram, "internal controller NVRAM check", data, PAGE_SIZE, path, kSkipInternalControllerNVRAMCheck13_3, sizeof(kSkipInternalControllerNVRAMCheck13_3), kSkipInternalControllerNVRAMCheckMask13_3, sizeof(kSkipInternalControllerNVRAMCheckMask13_3), kSkipInternalControllerNVRAMCheckPatched13_3, sizeof(kSkipInternalControllerNVRAMCheckPatched13_3), nullptr, 0);
        if (shouldPatchBoardId)
            patched |= searchAndPatch(PatchBtdBid, "board-id", data, PAGE_SIZE, path, boardIdsWithUSBBluetooth[0], kBoardIdSize, BaseDeviceInfo::get().boardIdentifier, kBoardIdSize);
        // Como upstream: la mascara tambien en el reemplazo, para que el call conserve su destino.
        // Sin ella se escribia "call +0" y el call real se perdia (rompia bluetoothd desde la 1.0.0).
        if (shouldPatchAddress)
            patched |= searchAndPatchWithMask(PatchAddress, "same-address check", data, PAGE_SIZE, path, kSkipAddressCheckOriginal, sizeof(kSkipAddressCheckOriginal), kSkipAddressCheckMask, sizeof(kSkipAddressCheckMask), kSkipAddressCheckPatched, sizeof(kSkipAddressCheckPatched), kSkipAddressCheckMask, sizeof(kSkipAddressCheckMask));
        if (shouldPatchA2DPCheck) {
            if (getKernelVersion() >= KernelVersion::Sonoma)
                patched |= searchAndPatchWithMask(PatchA2DP14, "fast-connect A2DP gate (macOS 14+)", data, PAGE_SIZE, path, kFastConnectA2DPGateOriginal14_0, sizeof(kFastConnectA2DPGateOriginal14_0), kFastConnectA2DPGateMask14_0, sizeof(kFastConnectA2DPGateMask14_0), kFastConnectA2DPGatePatched14_0, sizeof(kFastConnectA2DPGatePatched14_0), kFastConnectA2DPGateMask14_0, sizeof(kFastConnectA2DPGateMask14_0));
            else
                patched |= searchAndPatchWithMask(PatchA2DP12, "fast-connect A2DP gate (macOS 12/13)", data, PAGE_SIZE, path, kFastConnectA2DPGateOriginal12_0, sizeof(kFastConnectA2DPGateOriginal12_0), kFastConnectA2DPGateMask12_0, sizeof(kFastConnectA2DPGateMask12_0), kFastConnectA2DPGatePatched12_0, sizeof(kFastConnectA2DPGatePatched12_0), kFastConnectA2DPGateMask12_0, sizeof(kFastConnectA2DPGateMask12_0));
        }
    }
    return patched;
}

static void patched_cs_validate_page(vnode_t vp, memory_object_t pager, memory_object_offset_t page_offset, const void *data, int *validated_p, int *tainted_p, int *nx_p) {
    if (data == nullptr) {
        FunctionCast(patched_cs_validate_page, orig_cs_validate)(vp, pager, page_offset, data, validated_p, tainted_p, nx_p);
        return;
    }
    char path[PATH_MAX];
    int pathlen = PATH_MAX;
    static constexpr size_t dirLength = sizeof("/usr/sbin/")-1;
    bool blueTool = false;
    bool target = false;
    if (vn_getpath(vp, path, &pathlen) == 0 && UNLIKELY(strncmp(path, "/usr/sbin/", dirLength) == 0)) {
        blueTool = strcmp(path + dirLength, "BlueTool") == 0;
        target = blueTool || strcmp(path + dirLength, "bluetoothd") == 0;
    }
    if (!target) {
        FunctionCast(patched_cs_validate_page, orig_cs_validate)(vp, pager, page_offset, data, validated_p, tainted_p, nx_p);
        return;
    }

    IOLock *lock = patchedPagesLock;
    if (lock == nullptr) {
        // Tabla inactiva: validar y parchear, como antes de la proteccion.
        FunctionCast(patched_cs_validate_page, orig_cs_validate)(vp, pager, page_offset, data, validated_p, tainted_p, nx_p);
        applyPatches(blueTool, data, path);
        return;
    }

    bool again = false, failed = false, registered = false;
    IOLockLock(lock);
    uint32_t vid = vnodeVid(vp);
    if (revalidateEnabled) {
        size_t count = __atomic_load_n(&patchedPageCount, __ATOMIC_RELAXED);
        for (size_t i = 0; i < count; i++) {
            auto &rec = patchedPages[i];
            if (rec.vp == vp && rec.vid == vid && rec.offset == (off_t)page_offset && memcmp(data, rec.patched, PAGE_SIZE) == 0) {
                memcpy(const_cast<void *>(data), rec.original, PAGE_SIZE);
                again = true;
                break;
            }
        }
    }
    memcpy(scratchPage, data, PAGE_SIZE);

    FunctionCast(patched_cs_validate_page, orig_cs_validate)(vp, pager, page_offset, data, validated_p, tainted_p, nx_p);
    bool patched = applyPatches(blueTool, data, path);

    if (again) {
        __atomic_fetch_add(&revalidationCount, 1, __ATOMIC_RELAXED);
        failed = !(validated_p && *validated_p) || (tainted_p && *tainted_p);
        if (failed)
            __atomic_fetch_add(&revalidationFailureCount, 1, __ATOMIC_RELAXED);
    }
    if (patched)
        registered = rememberPatchedPage(vp, vid, (off_t)page_offset, scratchPage, static_cast<const uint8_t *>(data));
    IOLockUnlock(lock);

    if (again && !__atomic_exchange_n(&revalidationLogged, true, __ATOMIC_RELAXED))
        SYSLOG(MODULE_BTLFX, "page 0x%llx of %s was validated again with the patches applied; it was checked with its original bytes (%s); further revalidations are not logged",
               (unsigned long long)page_offset, path, failed ? "validation FAILED" : "validation ok");
    if ((again || registered) && publishCall != nullptr)
        thread_call_enter(publishCall);
}

static void processPatcher(KernelPatcher &patcher) {
    if (getKernelVersion() >= KernelVersion::Sonoma) {
        shouldPatchBoardId = checkKernelArgument("-btlfxboardid");
    } else {
        auto boardId = BaseDeviceInfo::get().boardIdentifier;
        auto boardIdSize = strlen(boardId) + 1;
        shouldPatchBoardId = boardIdSize == kBoardIdSize || boardIdSize == kBoardIdSizeLegacy;
        if (shouldPatchBoardId)
            for (size_t i = 0; i < arrsize(boardIdsWithUSBBluetooth); i++)
                if (strcmp(boardIdsWithUSBBluetooth[i], boardId) == 0) {
                    shouldPatchBoardId = false;
                    break;
                }
    }
    // 12.4 Beta 3+, XNU 21.5
    if ((getKernelVersion() == KernelVersion::Monterey && getKernelMinorVersion() >= 5) || getKernelVersion() > KernelVersion::Monterey)
        shouldPatchAddress = checkKernelArgument("-btlfxallowanyaddr");
    if (getKernelVersion() <= KernelVersion::Sonoma)
        shouldPatchNvramCheck = checkKernelArgument("-btlfxnvramcheck");
    shouldPatchA2DPCheck = checkKernelArgument("-btlfxa2dpcheck");
    if (shouldPatchA2DPCheck)
        SYSLOG(MODULE_BTLFX, "-btlfxa2dpcheck: Fast-Connect A2DP workaround enabled (bluetoothd Read Clock gate)");

    // Antes que cs_validate_page: si esto falla no se registra ninguna pagina y todo sigue como antes.
    evictEnabled = !checkKernelArgument("-ibtnoevict");
    revalidateEnabled = !checkKernelArgument("-ibtnorevalidate");
    if (!evictEnabled)
        SYSLOG(MODULE_BTLFX, "-ibtnoevict: patched pages are not evicted before pagein");
    if (!revalidateEnabled)
        SYSLOG(MODULE_BTLFX, "-ibtnorevalidate: patched pages are not checked with their original bytes on revalidation");

    vnodeVid = reinterpret_cast<t_vnode_vid>(patcher.solveSymbol(KernelPatcher::KernelID, "_vnode_vid"));
    if (vnodeVid == nullptr)
        patcher.clearError();
    if (evictEnabled) {
        ubcMsync = reinterpret_cast<t_ubc_msync>(patcher.solveSymbol(KernelPatcher::KernelID, "_ubc_msync"));
        if (ubcMsync == nullptr) {
            patcher.clearError();
            SYSLOG(MODULE_BTLFX, "failed to resolve ubc_msync, patched pages will not be evicted");
            evictEnabled = false;
        }
    }
    if (vnodeVid == nullptr) {
        SYSLOG(MODULE_BTLFX, "failed to resolve vnode_vid, patched pages will not be evicted nor revalidated");
        evictEnabled = revalidateEnabled = false;
    }

    if (evictEnabled || revalidateEnabled) {
        patchedPagesLock = IOLockAlloc();
        patchedPagesBlock = static_cast<uint8_t *>(IOMalloc(kPatchedPagesBlockSize));
        if (patchedPagesLock == nullptr || patchedPagesBlock == nullptr) {
            SYSLOG(MODULE_BTLFX, "failed to allocate the patched pages table, patched pages will not be evicted nor revalidated");
            releasePatchedTable();
            evictEnabled = revalidateEnabled = false;
        } else {
            bzero(patchedPagesBlock, kPatchedPagesBlockSize);
            for (size_t i = 0; i < kMaxPatchedPages; i++) {
                patchedPages[i].original = patchedPagesBlock + (2 * i) * PAGE_SIZE;
                patchedPages[i].patched = patchedPagesBlock + (2 * i + 1) * PAGE_SIZE;
            }
            scratchPage = patchedPagesBlock + kMaxPatchedPages * 2 * PAGE_SIZE;
            publishCall = thread_call_allocate(publishCounters, nullptr);
            if (publishCall == nullptr)
                SYSLOG(MODULE_BTLFX, "failed to allocate the counters thread call, counters will not be published");
        }
    }
    if (evictEnabled) {
        KernelPatcher::RouteRequest pageinRoute("_vnode_pagein", patched_vnode_pagein, orig_vnode_pagein);
        if (!patcher.routeMultipleLong(KernelPatcher::KernelID, &pageinRoute, 1)) {
            SYSLOG(MODULE_BTLFX, "failed to route vnode_pagein, patched pages will not be evicted");
            patcher.clearError();
            evictEnabled = false;
            if (!revalidateEnabled)
                releasePatchedTable();
        }
    }
    SYSLOG(MODULE_BTLFX, "patched page protections: eviction=%d revalidation=%d", evictEnabled, revalidateEnabled);

    KernelPatcher::RouteRequest csRoute("_cs_validate_page", patched_cs_validate_page, orig_cs_validate);
    if (!patcher.routeMultipleLong(KernelPatcher::KernelID, &csRoute, 1))
        SYSLOG(MODULE_BTLFX, "failed to route cs validation pages");
}

#pragma mark - Lilu
// Independent Lilu patch controls; the firmware IOKit driver is separate.
static void pluginStart() {
    const bool disableIntelPatch = checkKernelArgument("-ibtupatchoff");
    const bool disableBlueTool = checkKernelArgument("-ibtubluetooloff");
    SYSLOG("ibt", "start (IntelBTPatcher=%d BlueToolFixup=%d)", !disableIntelPatch, !disableBlueTool);
    if (!disableIntelPatch) {
        lilu.onKextLoadForce(&kextIOUSBHost, 1,
            [](void *, KernelPatcher &patcher, size_t index, mach_vm_address_t address, size_t size) {
                processUSBHost(patcher, index, address, size);
            });
    }
    if (!disableBlueTool) {
        lilu.onPatcherLoadForce([](void *, KernelPatcher &patcher) {
            processPatcher(patcher);
        });
    }
}



// Argumentos de arranque. Se aceptan tambien los de los kexts originales.
static const char *bootargOff[] { "-ibtoff", "-ibtcompatoff", "-btlfxoff" };
static const char *bootargDebug[] { "-ibtdbg", "-ibtcompatdbg", "-btlfxdbg" };
static const char *bootargBeta[] { "-ibtbeta", "-ibtcompatbeta", "-btlfxbeta" };

PluginConfiguration ADDPR(config) {
    xStringify(PRODUCT_NAME),
    parseModuleVersion(xStringify(MODULE_VERSION)),
    LiluAPI::AllowNormal | LiluAPI::AllowInstallerRecovery | LiluAPI::AllowSafeMode,
    bootargOff,
    arrsize(bootargOff),
    bootargDebug,
    arrsize(bootargDebug),
    bootargBeta,
    arrsize(bootargBeta),
    KernelVersion::Monterey,
    KernelVersion::Tahoe,
    pluginStart
};
