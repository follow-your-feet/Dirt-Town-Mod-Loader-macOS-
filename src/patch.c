// Writing to the game's code: makes the page a private writable copy, writes, restores r-x.
#include "loader.h"
#include <libkern/OSCacheControl.h>
#include <mach/mach.h>
#include <mach/mach_vm.h>
#include <mach-o/dyld.h>
#include <string.h>

#include <mach-o/loader.h>

// The game's image, found by type: with DYLD_INSERT_LIBRARIES image 0 is not always the executable.
uintptr_t ml_slide(void) {
    for (uint32_t i = 0; i < _dyld_image_count(); i++) {
        const struct mach_header *h = _dyld_get_image_header(i);
        if (h && h->filetype == MH_EXECUTE) return (uintptr_t)_dyld_get_image_vmaddr_slide(i);
    }
    return 0;
}

int ml_write_code(uintptr_t at, const void *bytes, size_t n) {
    mach_vm_address_t page = at & ~(mach_vm_address_t)(vm_page_size - 1);
    mach_vm_size_t len = (at + n) - page;
    kern_return_t kr = mach_vm_protect(mach_task_self(), page, len, FALSE,
                                       VM_PROT_READ | VM_PROT_WRITE | VM_PROT_COPY);
    if (kr != KERN_SUCCESS) { ml_log("patch %lx: make writable failed: %s", (unsigned long)at, mach_error_string(kr)); return -1; }
    memcpy((void *)at, bytes, n);
    kr = mach_vm_protect(mach_task_self(), page, len, FALSE, VM_PROT_READ | VM_PROT_EXECUTE);
    if (kr != KERN_SUCCESS) { ml_log("patch %lx: make executable failed: %s", (unsigned long)at, mach_error_string(kr)); return -1; }
    sys_icache_invalidate((void *)at, n);
    return 0;
}

// Points the game's imports of a function (its __got slots) at a replacement: its calls into a system library or
// libsteam_api go there. A code mod is opened too late for dyld's interposing, so this is how it wraps an import.
#include <dlfcn.h>
int ml_rebind(const char *name, void *replacement, void **original) {
    void *target = dlsym(RTLD_DEFAULT, name);
    if (!target) { ml_log("rebind %s: no such function", name); return 0; }
    if (original) *original = target;
    int n = 0;
    for (uint32_t i = 0; i < _dyld_image_count(); i++) {
        const struct mach_header_64 *h = (const struct mach_header_64 *)_dyld_get_image_header(i);
        if (!h || h->filetype != MH_EXECUTE) continue;
        uintptr_t slide = (uintptr_t)_dyld_get_image_vmaddr_slide(i);
        const struct load_command *lc = (const void *)(h + 1);
        for (uint32_t c = 0; c < h->ncmds; c++, lc = (const void *)((const char *)lc + lc->cmdsize)) {
            if (lc->cmd != LC_SEGMENT_64) continue;
            const struct segment_command_64 *seg = (const void *)lc;
            const struct section_64 *s = (const void *)(seg + 1);
            for (uint32_t k = 0; k < seg->nsects; k++, s++) {
                if (strcmp(s->sectname, "__got") && strcmp(s->sectname, "__la_symbol_ptr")) continue;
                void **slot = (void **)(s->addr + slide);
                for (size_t j = 0; j < s->size / sizeof(void *); j++) {
                    if (slot[j] != target) continue;
                    mach_vm_address_t page = (mach_vm_address_t)&slot[j] & ~(mach_vm_address_t)(vm_page_size - 1);
                    mach_vm_protect(mach_task_self(), page, vm_page_size, FALSE, VM_PROT_READ | VM_PROT_WRITE | VM_PROT_COPY);
                    slot[j] = replacement;
                    mach_vm_protect(mach_task_self(), page, vm_page_size, FALSE, VM_PROT_READ);
                    n++;
                }
            }
        }
    }
    ml_log("rebind %s: %d slot(s)", name, n);
    return n;
}
