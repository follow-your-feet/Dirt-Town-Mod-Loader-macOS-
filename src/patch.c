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
