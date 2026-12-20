#include <ctype.h>
#include <dirent.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>

#include "dxvm_private.h"
#include "dxvm_log.h"
#include "dxvm_trampolines.h"
#include "dxvm_entrypoints.h"

static int __log_level;
static FILE* __log_fd;
static bool __log_initialized;
static double __start_ms;

FILE* get_dxvm_log_fd() {
    return __log_fd;
}

static int __cmd_log_level;
static FILE* __cmd_log_fd;
static bool __cmd_log_initialized;

FILE* get_dxvm_cmd_log_fd() {
    return __cmd_log_fd;
}

static void cleanup_log_file(void) {
    if (__log_fd) {
        fclose(__log_fd);
        __log_fd = NULL;
    }
}

static void cleanup_cmd_log_file(void) {
    if (__cmd_log_fd) {
        fclose(__cmd_log_fd);
        __cmd_log_fd = NULL;
    }
}

void get_current_time_string(char* buffer, size_t bufferSize) {
    time_t now = time(NULL);
    struct tm *tm_info = localtime(&now);
    if (tm_info == NULL) {
        buffer[0] = '\0';
        return;
    }
    strftime(buffer, bufferSize, "%Y_%m_%d_%H_%M_%S", tm_info);
}

static double get_current_seconds() {
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec / 1.0e9;
}

static FILE* open_log_file(const char* prefix) {
    char time_str[20];
    get_current_time_string(time_str, sizeof(time_str));
    char path[256];
    sprintf(path, "/sdcard/Documents/Wrapper/%s_%s.%s.%d.txt", prefix, time_str, getprogname(), getpid());
    return fopen(path, "a");
}

int should_log_cmd() {
    if (__cmd_log_initialized) {
        return __cmd_log_level;
    }
    __cmd_log_initialized = true;

    const char *log_level = getenv("DXVM_CMD_LOG_LEVEL");
    LOG("Logging cmds at %s", log_level);
    if (!log_level) {
        __cmd_log_level = VK_CMD_NONE;
    } else if (strcmp(log_level, "all") == 0) {
        __cmd_log_level = VK_CMD_ALL;
    } else if (strcmp(log_level, "name") == 0) {
        __cmd_log_level = VK_CMD_NAME;
    } else if (strcmp(log_level, "none") == 0) {
        __cmd_log_level = VK_CMD_NONE;
    } else {
        __cmd_log_level = VK_CMD_ALL;
    }

    if (__cmd_log_level != LOG_LEVEL_NONE) {
        __cmd_log_fd = open_log_file("dxvm_cmds");
        if (!__cmd_log_fd) {
            // Try to log to stdout / winelogs
            __cmd_log_fd = stdout;
        } else {
            /* Hitch diagnostics: with the name-level command log the per-call
             * flush is skipped, so a hanging process would lose the buffered
             * tail including the entrypoint it stopped in. Make the fd
             * unbuffered while hitch diag is on. */
            if (CHECK_FLAG("DXVM_HITCH_DIAG"))
                setvbuf(__cmd_log_fd, NULL, _IONBF, 0);
            atexit(cleanup_cmd_log_file);
        }
    }

    return __cmd_log_level;
}

int should_log() {
    if (__log_initialized) {
        return __log_level;
    }
    __log_initialized = true;

    __start_ms = get_current_seconds();

    const char *log_level = getenv("DXVM_LOG_LEVEL");
    LOG("Logging logs at %s", log_level);
    if (!log_level) {
        __log_level = LOG_LEVEL_ERROR;
    } else if (strcmp(log_level, "all") == 0) {
        __log_level = LOG_LEVEL_ALL;
    } else if (strcmp(log_level, "trace") == 0) {
        __log_level = LOG_LEVEL_TRACE;
    } else if (strcmp(log_level, "debug") == 0) {
        __log_level = LOG_LEVEL_DEBUG;
    } else if (strcmp(log_level, "verbose") == 0) {
        __log_level = LOG_LEVEL_VERBOSE;
    } else if (strcmp(log_level, "error") == 0) {
        __log_level = LOG_LEVEL_ERROR;
    } else {
        __log_level = LOG_LEVEL_NONE;
    }

    if (__log_level != LOG_LEVEL_NONE) {
        __log_fd = open_log_file("dxvm_log");
        // If __log_fd failed to open, still log to logcat
        if (!__log_fd) {
            // Try to log to stdout / winelogs
            __log_fd = stdout;
        } else {
            atexit(cleanup_log_file);
        }
    }

    return __log_level;
}

void wlog(const char* fmt, ...) {
    FILE* fd = __log_fd;
    if (!fd) {
        return;
    }
    fprintf(fd, "[%06.2f] ", (get_current_seconds() - __start_ms));
    va_list args;
    va_start(args, fmt);
    vfprintf(fd, fmt, args);
    va_end(args);
    fprintf(fd, "\n");
    fflush(fd);
}

VKAPI_ATTR VkBool32 VKAPI_CALL
dxvm_debug_callback(
    VkDebugUtilsMessageSeverityFlagBitsEXT           messageSeverity,
    VkDebugUtilsMessageTypeFlagsEXT                  messageType,
    const VkDebugUtilsMessengerCallbackDataEXT*      pCallbackData,
    void*                                            pUserData)
{
    LOG("[Mesa]: %s", pCallbackData->pMessage);
    switch (messageSeverity) {
        case VK_DEBUG_UTILS_MESSAGE_SEVERITY_VERBOSE_BIT_EXT:
            WLOGD("[Mesa] %s", pCallbackData->pMessage);
            break;
        case VK_DEBUG_UTILS_MESSAGE_SEVERITY_INFO_BIT_EXT:
            WLOG("[Mesa] %s", pCallbackData->pMessage);
            break;
        default:
            WLOGE("[Mesa] %s", pCallbackData->pMessage);
            break;
    }
    return VK_FALSE;
}


static void print_vendor_fault_binary(uint32_t size, const void* dump) {
    const uint32_t* pQuads = (const uint32_t*) dump;
    const uint8_t* pChars = (const uint8_t*) dump;
    if (size == 0 || !dump) {
        return;
    }
    int i = 0;
    while (i < size) {
#define QUAD(n) pQuads[(i / 4) + n]
#define UNROLL(bytes, fmt, ...) \
        if (i + bytes - 1 < size) { \
            WLOGE("  .dump(%p)[%04x]:" fmt, dump, i, __VA_ARGS__); \
            i += bytes; \
            continue; \
        }

        UNROLL(32, "%08x %08x %08x %08x", QUAD(0), QUAD(1), QUAD(2), QUAD(3));
        UNROLL(24, "%08x %08x %08x", QUAD(0), QUAD(1), QUAD(2));
        UNROLL(16, "%08x %08x", QUAD(0), QUAD(1));
        UNROLL(8, "%08x", QUAD(0));

        if (i % 8 == 0) {
            WLOGE("  .dump(%p)[%04x]: ", dump, i);
        }
        WLOGE("      %02x", pChars[i]);
        i++;
#undef QUAD
#undef UNROLL
    }
}

void dxvm_log_device_fault(struct dxvm_device *device, const char* call)
{
    WLOGE("FATAL: %s failed with a GPU fault, the game will now crash", call);

    if (!device || !device->physical->base_supported_extensions.EXT_device_fault) {
        WLOGE("+ VK_EXT_device_fault not supported.");
        return;
    }

    if (!device->physical->base_supported_features.deviceFault) {
        WLOGE("+ VK_EXT_device_fault supported, but the 'deviceFault' feature was not enabled.");
        return;
    }

    VkDeviceFaultCountsEXT fault_counts = { 0 };
    fault_counts.sType = VK_STRUCTURE_TYPE_DEVICE_FAULT_COUNTS_EXT;
    VkResult result = WCHECK(GetDeviceFaultInfoEXT((VkDevice)device, &fault_counts, NULL));
    if (result == VK_INCOMPLETE) {
        WLOGE("WARN: Got an incomplete from GetDeviceFaultInfoEXT");
    }

    if (result != VK_SUCCESS && result != VK_INCOMPLETE) {
        WLOGE("Failed to get the fault_counts from GetDeviceFaultInfoEXT");
        return;
    }

    WLOGE("Fault counts: addressInfoCount=%d, vendorInfoCount=%d, vendorBinarySize=%d",
        fault_counts.addressInfoCount, fault_counts.vendorInfoCount, fault_counts.vendorBinarySize);

    if (fault_counts.addressInfoCount == 0 &&
        fault_counts.vendorInfoCount == 0 &&
        fault_counts.vendorBinarySize == 0) {
        WLOGE("+ Device lost, but no fault info was recorded by the driver.");
        return;
    }

    const bool vendor_binary_feature_enabled =
        device->physical->base_supported_features.deviceFaultVendorBinary;
    if (!device->physical->base_supported_features.deviceFaultVendorBinary) {
        WLOGE("+ deviceFaultVendorBinary feature not available, cannot dump vendor specific fault info");
    }

    VkDeviceFaultInfoEXT fault_info = {
        .sType = VK_STRUCTURE_TYPE_DEVICE_FAULT_INFO_EXT,
    };

    fault_info.pAddressInfos = NULL;
    fault_info.pVendorInfos = NULL;
    fault_info.pVendorBinaryData = NULL;

    if (fault_counts.addressInfoCount > 0) {
        fault_info.pAddressInfos = VK_ALLOC2(device, VkDeviceFaultAddressInfoEXT,
                                             fault_counts.addressInfoCount * sizeof(VkDeviceFaultAddressInfoEXT));
    }

    if (fault_counts.vendorInfoCount > 0) {
        fault_info.pVendorInfos = VK_ALLOC2(device, VkDeviceFaultVendorInfoEXT,
                                            fault_counts.vendorInfoCount * sizeof(VkDeviceFaultVendorInfoEXT));
    }

    if (vendor_binary_feature_enabled && fault_counts.vendorBinarySize > 0) {
        fault_info.pVendorBinaryData = VK_ALLOC2(device, uint8_t, fault_counts.vendorBinarySize);
    }

    result = WCHECK(GetDeviceFaultInfoEXT((VkDevice)device, &fault_counts, &fault_info));
    if (result == VK_SUCCESS) {
        WLOGE("--- VULKAN DEVICE FAULT DETECTED ---");
        WLOGE("Description: %s", fault_info.description);
        for (uint32_t i = 0; i < fault_counts.addressInfoCount; i++) {
            WLOGE(".pAddressInfos[%d]", i);
            LOG_STRUCT_AT(ERROR, VkDeviceFaultAddressInfoEXT, &fault_info.pAddressInfos[i]);
        }
        for (uint32_t i = 0; i < fault_counts.vendorInfoCount; i++) {
            WLOGE(".pVendorInfos[%d]", i);
            LOG_STRUCT_AT(ERROR, VkDeviceFaultVendorInfoEXT, &fault_info.pVendorInfos[i]);
        }
        if (fault_info.pVendorBinaryData && fault_counts.vendorBinarySize > 0) {
            WLOGE("  Vendor binary crash dump retrieved (%llu bytes).", fault_counts.vendorBinarySize);
            print_vendor_fault_binary(fault_counts.vendorBinarySize, fault_info.pVendorBinaryData);
        }
        WLOGE("--- END FAULT INFO ---");
    } else {
        WLOGE("Failed to get the fault_info from GetDeviceFaultInfoEXT");
    }

    if (fault_info.pAddressInfos)
        vk_free(&device->vk.alloc, fault_info.pAddressInfos);
    if (fault_info.pVendorInfos)
        vk_free(&device->vk.alloc, fault_info.pVendorInfos);
    if (fault_info.pVendorBinaryData)
        vk_free(&device->vk.alloc, fault_info.pVendorBinaryData);
}

/* Hitch-style wait diagnostics (DXVM_HITCH_DIAG=1): time spent in the
 * handwritten acquire, present, and app wait entrypoints is accumulated per
 * category. A one-second heartbeat snapshots the sums and the currently
 * inside tracked call, so a hang inside one of them stays visible in the log
 * after the process is killed. */
static bool __hitch_started;
static bool __hitch_enabled;
static uint64_t __hitch_threshold_ns = 100000000ull;
static _Atomic uint64_t __hitch_app_wait_ns;
static _Atomic uint64_t __hitch_acquire_ns;
static _Atomic uint64_t __hitch_present_ns;
static _Atomic uint64_t __hitch_submit_ns;
static _Atomic uint64_t __hitch_pipeline_ns;
static _Atomic uint64_t __hitch_map_ns;
static _Atomic uint64_t __hitch_alloc_ns;
#define DXVM_HITCH_SITE_COUNT 8
static _Atomic uint64_t __hitch_inside[DXVM_HITCH_SITE_COUNT];
static _Atomic uint64_t __hitch_inside_since_ns[DXVM_HITCH_SITE_COUNT];
static _Atomic uint64_t __hitch_prev_present_ns;
static _Atomic unsigned __hitch_present_count;
static unsigned __hitch_last_presents_seen;
static unsigned __hitch_stall_dumps;
#define DXVM_HITCH_MAX_STALL_DUMPS 10u

uint64_t
dxvm_hitch_now_ns(void)
{
    struct timespec ts = { 0 };
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t) ts.tv_sec * 1000000000ull + ts.tv_nsec;
}

bool
dxvm_hitch_enabled(void)
{
    return __hitch_enabled;
}

static const char *
dxvm_hitch_site_name(enum dxvm_hitch_site site)
{
    switch (site) {
    case DXVM_HITCH_APP_WAIT: return "app_wait";
    case DXVM_HITCH_ACQUIRE: return "acquire";
    case DXVM_HITCH_PRESENT: return "present";
    case DXVM_HITCH_SUBMIT: return "submit";
    case DXVM_HITCH_PIPELINE: return "pipeline";
    case DXVM_HITCH_MAP: return "map";
    case DXVM_HITCH_ALLOC: return "alloc";
    default: return "none";
    }
}

static long
dxvm_hitch_tid(void)
{
    return (long) syscall(SYS_gettid);
}

uint64_t
dxvm_hitch_begin(enum dxvm_hitch_site site)
{
    if (!__hitch_enabled || site <= DXVM_HITCH_NONE || site >= DXVM_HITCH_SITE_COUNT)
        return 0;
    uint64_t now = dxvm_hitch_now_ns();
    atomic_store(&__hitch_inside[site], (uint64_t) (uint32_t) dxvm_hitch_tid());
    atomic_store(&__hitch_inside_since_ns[site], now);
    return now;
}

void
dxvm_hitch_end(enum dxvm_hitch_site site, uint64_t start_ns, const char *fn)
{
    if (!__hitch_enabled || start_ns == 0)
        return;
    uint64_t now = dxvm_hitch_now_ns();
    uint64_t dur = now >= start_ns ? now - start_ns : 0;

    switch (site) {
    case DXVM_HITCH_APP_WAIT:
        atomic_fetch_add(&__hitch_app_wait_ns, dur);
        break;
    case DXVM_HITCH_ACQUIRE:
        atomic_fetch_add(&__hitch_acquire_ns, dur);
        break;
    case DXVM_HITCH_PRESENT:
        atomic_fetch_add(&__hitch_present_ns, dur);
        break;
    case DXVM_HITCH_SUBMIT:
        atomic_fetch_add(&__hitch_submit_ns, dur);
        break;
    case DXVM_HITCH_PIPELINE:
        atomic_fetch_add(&__hitch_pipeline_ns, dur);
        break;
    case DXVM_HITCH_MAP:
        atomic_fetch_add(&__hitch_map_ns, dur);
        break;
    case DXVM_HITCH_ALLOC:
        atomic_fetch_add(&__hitch_alloc_ns, dur);
        break;
    default:
        break;
    }

    if (site > DXVM_HITCH_NONE && site < DXVM_HITCH_SITE_COUNT &&
        atomic_load(&__hitch_inside[site]) == (uint64_t) (uint32_t) dxvm_hitch_tid())
        atomic_store(&__hitch_inside[site], 0);

    if (site != DXVM_HITCH_PRESENT && dur > __hitch_threshold_ns) {
        WLOGE("[HITCH] long fn=%s ms=%llu tid=%ld",
              fn ? fn : dxvm_hitch_site_name(site),
              (unsigned long long) (dur / 1000000ull), dxvm_hitch_tid());
    }
}

void
dxvm_hitch_on_present(uint32_t image_index)
{
    if (!__hitch_enabled)
        return;
    uint64_t now = dxvm_hitch_now_ns();
    unsigned count = atomic_fetch_add(&__hitch_present_count, 1) + 1;
    uint64_t prev = atomic_exchange(&__hitch_prev_present_ns, now);
    if (prev == 0)
        return;
    uint64_t interval = now >= prev ? now - prev : 0;
    if (interval <= __hitch_threshold_ns)
        return;
    uint64_t app_wait = atomic_exchange(&__hitch_app_wait_ns, 0);
    uint64_t acquire = atomic_exchange(&__hitch_acquire_ns, 0);
    uint64_t present = atomic_exchange(&__hitch_present_ns, 0);
    uint64_t submit = atomic_exchange(&__hitch_submit_ns, 0);
    uint64_t pipeline = atomic_exchange(&__hitch_pipeline_ns, 0);
    uint64_t map = atomic_exchange(&__hitch_map_ns, 0);
    uint64_t alloc = atomic_exchange(&__hitch_alloc_ns, 0);
    WLOGE("[HITCH] window presents=%u image=%u window_ms=%llu app_wait_ms=%llu acquire_ms=%llu present_ms=%llu submit_ms=%llu pipeline_ms=%llu map_ms=%llu alloc_ms=%llu",
          count, image_index,
          (unsigned long long) (interval / 1000000ull),
          (unsigned long long) (app_wait / 1000000ull),
          (unsigned long long) (acquire / 1000000ull),
          (unsigned long long) (present / 1000000ull),
          (unsigned long long) (submit / 1000000ull),
          (unsigned long long) (pipeline / 1000000ull),
          (unsigned long long) (map / 1000000ull),
          (unsigned long long) (alloc / 1000000ull));
}

static bool
dxvm_hitch_read_small(const char *path, char *buf, size_t size)
{
    FILE *f = fopen(path, "r");
    if (!f)
        return false;
    size_t n = fread(buf, 1, size - 1, f);
    fclose(f);
    buf[n] = '\0';
    size_t len = strlen(buf);
    while (len > 0 && (buf[len - 1] == '\n' || buf[len - 1] == '\r'))
        buf[--len] = '\0';
    return true;
}

static void
dxvm_hitch_dump_threads(void)
{
    DIR *dir = opendir("/proc/self/task");
    if (!dir)
        return;
    struct dirent *entry;
    while ((entry = readdir(dir)) != NULL) {
        if (!isdigit((unsigned char) entry->d_name[0]))
            continue;
        char path[256];
        char comm[128] = "?";
        char stat_buf[512] = "";
        char wchan[128] = "?";
        char state = '?';

        snprintf(path, sizeof(path), "/proc/self/task/%s/comm", entry->d_name);
        dxvm_hitch_read_small(path, comm, sizeof(comm));
        unsigned long long utime = 0, stime = 0;
        snprintf(path, sizeof(path), "/proc/self/task/%s/stat", entry->d_name);
        if (dxvm_hitch_read_small(path, stat_buf, sizeof(stat_buf))) {
            const char *close_paren = strrchr(stat_buf, ')');
            if (close_paren && close_paren[1] == ' ' && close_paren[2])
                state = close_paren[2];
            if (close_paren) {
                /* stat fields after comm: field 3 is state, 14 is utime,
                 * 15 is stime. Parsing whitespace-separated tokens after the
                 * last ')' keeps this robust for names containing spaces. */
                const char *p = close_paren + 2;
                for (int field = 3; field <= 15 && p; field++) {
                    char *endp = NULL;
                    if (field == 14)
                        utime = strtoull(p, &endp, 10);
                    else if (field == 15)
                        stime = strtoull(p, &endp, 10);
                    else
                        (void) strtoull(p, &endp, 10);
                    if (!endp || endp == p)
                        break;
                    p = (*endp == ' ') ? endp + 1 : endp;
                }
            }
        }
        snprintf(path, sizeof(path), "/proc/self/task/%s/wchan", entry->d_name);
        dxvm_hitch_read_small(path, wchan, sizeof(wchan));

        WLOGM("[HITCH] thread tid=%s comm=%s state=%c wchan=%s cpu_ticks=%llu",
              entry->d_name, comm, state, wchan, utime + stime);

        snprintf(path, sizeof(path), "/proc/self/task/%s/stack", entry->d_name);
        FILE *stack = fopen(path, "r");
        if (stack) {
            char line[256];
            for (int i = 0; i < 6 && fgets(line, sizeof(line), stack); i++) {
                size_t len = strlen(line);
                while (len > 0 && (line[len - 1] == '\n' || line[len - 1] == '\r'))
                    line[--len] = '\0';
                WLOGM("[HITCH] stack tid=%s %s", entry->d_name, line);
            }
            fclose(stack);
        }
    }
    closedir(dir);
}

static void *
dxvm_hitch_heartbeat(void *arg)
{
    (void) arg;
    for (;;) {
        sleep(1);
        uint64_t now = dxvm_hitch_now_ns();
        char inside[512] = "";
        for (int i = DXVM_HITCH_APP_WAIT; i < DXVM_HITCH_SITE_COUNT; i++) {
            uint64_t tid = atomic_load(&__hitch_inside[i]);
            if (!tid)
                continue;
            uint64_t since = atomic_load(&__hitch_inside_since_ns[i]);
            uint64_t inside_ms =
                (since != 0 && now >= since) ? (now - since) / 1000000ull : 0;
            char seg[96];
            snprintf(seg, sizeof(seg), "%s%s:%lu:%llu",
                     inside[0] ? "," : "",
                     dxvm_hitch_site_name((enum dxvm_hitch_site) i),
                     (unsigned long) tid,
                     (unsigned long long) inside_ms);
            strncat(inside, seg, sizeof(inside) - strlen(inside) - 1);
        }
        unsigned presents = atomic_load(&__hitch_present_count);
        WLOGM("[HITCH] alive presents=%u app_wait_ms=%llu acquire_ms=%llu present_ms=%llu submit_ms=%llu pipeline_ms=%llu map_ms=%llu alloc_ms=%llu inside=%s",
              presents,
              (unsigned long long) (atomic_load(&__hitch_app_wait_ns) / 1000000ull),
              (unsigned long long) (atomic_load(&__hitch_acquire_ns) / 1000000ull),
              (unsigned long long) (atomic_load(&__hitch_present_ns) / 1000000ull),
              (unsigned long long) (atomic_load(&__hitch_submit_ns) / 1000000ull),
              (unsigned long long) (atomic_load(&__hitch_pipeline_ns) / 1000000ull),
              (unsigned long long) (atomic_load(&__hitch_map_ns) / 1000000ull),
              (unsigned long long) (atomic_load(&__hitch_alloc_ns) / 1000000ull),
              inside[0] ? inside : "none");

        if (presents != __hitch_last_presents_seen) {
            __hitch_last_presents_seen = presents;
            __hitch_stall_dumps = 0;
        } else if (__hitch_stall_dumps < DXVM_HITCH_MAX_STALL_DUMPS) {
            __hitch_stall_dumps++;
            dxvm_hitch_dump_threads();
        }
    }
    return NULL;
}

void
dxvm_hitch_init(void)
{
    if (__hitch_started)
        return;
    __hitch_started = true;
    if (!CHECK_FLAG("DXVM_HITCH_DIAG"))
        return;
    if (should_log() == LOG_LEVEL_NONE)
        return;
    __hitch_enabled = true;

    const char *ms = getenv("DXVM_HITCH_MS");
    if (ms && atoi(ms) > 0)
        __hitch_threshold_ns = (uint64_t) atoi(ms) * 1000000ull;

    WLOGM("[HITCH] diag start threshold_ms=%llu",
          (unsigned long long) (__hitch_threshold_ns / 1000000ull));

    pthread_t thread;
    if (pthread_create(&thread, NULL, dxvm_hitch_heartbeat, NULL) == 0) {
        pthread_detach(thread);
    } else {
        WLOGE("[HITCH] failed to start heartbeat thread");
    }
}
