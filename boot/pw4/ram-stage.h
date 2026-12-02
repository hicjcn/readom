/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef READOM_PW4_RAM_STAGE_H
#define READOM_PW4_RAM_STAGE_H
#include <linux/mutex.h>
#include "sha256.h"

/* The module only holds kernel-owned source pages. Destination addresses are
 * tested for overlap; no execution or writes to them are possible here. */
static DEFINE_MUTEX(ram_stage_lock);
struct ram_held_allocation {
    struct page *page;
    unsigned int order;
};
static struct page **source_pages;
static struct ram_held_allocation *held_pages;
static unsigned int ram_received, ram_source_pages, ram_held_pages, ram_verified;
static unsigned int held_limit, held_allocations;
module_param(ram_received, uint, 0444);
module_param(ram_source_pages, uint, 0444);
module_param(ram_held_pages, uint, 0444);
module_param(ram_verified, uint, 0444);

#ifdef RAM_PANEL_VCOM_OFFSET
static int panel_vcom_uv;
static unsigned int panel_hwid;
module_param(panel_vcom_uv, int, 0200);
module_param(panel_hwid, uint, 0200);

static int set_panel_calibration(void)
{
    int vcom = READ_ONCE(panel_vcom_uv);
    unsigned int hwid = READ_ONCE(panel_hwid);
    __be32 *vcom_cell, *hwid_cell;

    if (vcom < -5002000 || vcom > -625000 || !hwid || hwid > 255)
        return -EINVAL;
    BUILD_BUG_ON(RAM_PANEL_VCOM_OFFSET % 4 || RAM_PANEL_HWID_OFFSET % 4 ||
                 RAM_PANEL_VCOM_OFFSET > RAM_PAYLOAD_BYTES - 4 || RAM_PANEL_HWID_OFFSET > RAM_PAYLOAD_BYTES - 4 ||
                 RAM_PANEL_VCOM_OFFSET == RAM_PANEL_HWID_OFFSET);
    vcom_cell = page_address(source_pages[RAM_PANEL_VCOM_OFFSET >> PAGE_SHIFT]) + (RAM_PANEL_VCOM_OFFSET & (PAGE_SIZE - 1));
    hwid_cell = page_address(source_pages[RAM_PANEL_HWID_OFFSET >> PAGE_SHIFT]) + (RAM_PANEL_HWID_OFFSET & (PAGE_SIZE - 1));
    if (*vcom_cell != cpu_to_be32(RAM_PANEL_VCOM_SENTINEL) || *hwid_cell != cpu_to_be32(RAM_PANEL_HWID_SENTINEL))
        return -EBADMSG;
    *vcom_cell = cpu_to_be32(vcom);
    *hwid_cell = cpu_to_be32(hwid);
    return 0;
}
#endif

#ifdef RAM_REHEARSAL
static struct page *allocate_ram_pages(unsigned int order, gfp_t flags, unsigned int skip_section);
#include "ram-rehearsal.h"
#endif

static void discard_ram_stage(void)
{
#ifdef RAM_REHEARSAL
    discard_rehearsal();
#endif
    while (ram_source_pages)
        __free_page(source_pages[--ram_source_pages]);
    while (held_allocations) {
        struct ram_held_allocation *held = &held_pages[--held_allocations];

        __free_pages(held->page, held->order);
    }
    ram_held_pages = 0;
    kfree(source_pages);
    kfree(held_pages);
    source_pages = NULL;
    held_pages = NULL;
}

static struct page *allocate_ram_pages(unsigned int order, gfp_t flags, unsigned int skip_section)
{
    struct page *page;
    unsigned int index, physical;

    /* Keep rejected destinations until staging finishes so an allocation
     * cannot return a previously rejected page. The ranges bound holds. */
    while ((page = alloc_pages(GFP_KERNEL | __GFP_NORETRY | __GFP_NOWARN | flags, order))) {
        physical = page_to_phys(page);
        if (physical < PW4_RAM_BASE || physical > PW4_RAM_END - (PAGE_SIZE << order)) {
            __free_pages(page, order);
            break;
        }
        for (index = 0; index < (1u << order); ++index)
            if (((physical + index * PAGE_SIZE) >> 20) == skip_section ||
                !pw4_source_page(physical + index * PAGE_SIZE, planned_regions, ARRAY_SIZE(planned_regions)))
                break;
        if (index == (1u << order))
            return page;
        if (held_allocations == held_limit) {
            __free_pages(page, order);
            break;
        }
        held_pages[held_allocations++] = (struct ram_held_allocation){page, order};
        ram_held_pages += 1u << order;
    }
    return NULL;
}

static struct page *allocate_ram_source(void)
{
    struct page *page = allocate_ram_pages(0, 0, ~0u);

    if (page)
        source_pages[ram_source_pages++] = page;
    return page;
}

static int verify_ram_sources(void)
{
    SHA256_CTX ctx;
    u8 digest[SHA256_BLOCK_SIZE];
    unsigned int index;

    sha256_init(&ctx);
    for (index = 0; index < ram_source_pages; ++index) {
        struct page *page = source_pages[index];
        unsigned int physical = page_to_phys(page);

        if ((unsigned long)page_address(page) != physical ||
            !pw4_source_page(physical, planned_regions, ARRAY_SIZE(planned_regions)))
            return -ERANGE;
        sha256_update(&ctx, page_address(page), PAGE_SIZE);
    }
    sha256_final(&ctx, digest);
    if (memcmp(digest, ram_payload_sha256, sizeof(digest)))
        return -EBADMSG;
#ifdef RAM_PANEL_VCOM_OFFSET
    return set_panel_calibration();
#else
    return 0;
#endif
}

static ssize_t stage_ram_write(struct file *file, const char __user *data, size_t bytes, loff_t *offset)
{
    size_t done = 0;
    int error = 0;

    if (!capable(CAP_SYS_ADMIN))
        return -EPERM;
    if (mutex_lock_interruptible(&ram_stage_lock))
        return -EINTR;
    if (!source_pages || *offset != ram_received || ram_verified || bytes > RAM_PAYLOAD_BYTES - ram_received) {
        error = -EINVAL;
        goto out;
    }
    while (done < bytes) {
        unsigned int index = ram_received >> PAGE_SHIFT;
        unsigned int within = ram_received & (PAGE_SIZE - 1);
        size_t chunk = min_t(size_t, bytes - done, PAGE_SIZE - within);
        struct page *page = within ? source_pages[index] : allocate_ram_source();

        if (!page || copy_from_user(page_address(page) + within, data + done, chunk)) {
            error = page ? -EFAULT : -ENOMEM;
            goto discard;
        }
        ram_received += chunk;
        done += chunk;
    }
    if (ram_received == RAM_PAYLOAD_BYTES) {
        error = verify_ram_sources();
        if (error)
            goto discard;
        smp_store_release(&ram_verified, 1);
    }
    *offset += done;
    goto out;
discard:
    discard_ram_stage();
out:
    mutex_unlock(&ram_stage_lock);
    return error ? error : (ssize_t)done;
}

static const struct file_operations ram_stage_fops = {
    .owner = THIS_MODULE,
    .write = stage_ram_write,
    .llseek = no_llseek,
};

static struct miscdevice ram_stage_device = {
    .minor = MISC_DYNAMIC_MINOR,
    .name = "readom-pw4-ram-stage",
    .fops = &ram_stage_fops,
    .mode = 0600,
};

static int register_ram_stage(void)
{
    unsigned int index;
    int error;

    for (index = 0; index < ARRAY_SIZE(planned_regions); ++index)
        held_limit += (planned_regions[index].end - planned_regions[index].start) >> PAGE_SHIFT;
#ifdef RAM_REHEARSAL
    /* The control section also excludes the requesting task's stack section. */
    held_limit += 1u << (20 - PAGE_SHIFT);
#endif
    source_pages = kcalloc(RAM_PAYLOAD_BYTES >> PAGE_SHIFT, sizeof(*source_pages), GFP_KERNEL | __GFP_NORETRY);
    held_pages = kcalloc(held_limit, sizeof(*held_pages), GFP_KERNEL | __GFP_NORETRY);
    error = source_pages && held_pages ? misc_register(&ram_stage_device) : -ENOMEM;
    if (error)
        discard_ram_stage();
    return error;
}

static void unregister_ram_stage(void)
{
    misc_deregister(&ram_stage_device);
    discard_ram_stage();
}
#endif
