/* SPDX-License-Identifier: GPL-2.0-only */
#include <linux/capability.h>
#include <linux/cpumask.h>
#include <linux/fs.h>
#include <linux/interrupt.h>
#include <linux/miscdevice.h>
#include <linux/mm.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/slab.h>
#include <linux/suspend.h>
#include <linux/syscore_ops.h>
#include <linux/uaccess.h>
#include <linux/utsname.h>
#include <asm/memory.h>
#include "handoff-plan.h"
#include "target-plan.h"

#if !defined(CONFIG_ARM) || !defined(CONFIG_SMP) || defined(CONFIG_ARM_LPAE) || PAGE_SHIFT != 12
#error "The PW4 probe requires the stock ARMv7 short-descriptor SMP configuration"
#endif

static unsigned int online_cpus;
static unsigned int possible_cpus;
module_param(online_cpus, uint, 0444);
module_param(possible_cpus, uint, 0444);

struct table_sample {
    unsigned int ttbcr, ttbr_flags, sctlr, prrr, nmrr, dacr;
    unsigned int pgd_sampled, identity_ranges;
};

#include "dma-probe.h"
#ifdef RAM_PAYLOAD_BYTES
#include "ram-stage.h"
#endif
#ifdef RAM_BOOT
#include "ram-boot.h"
#endif

static struct table_sample running, core;
static unsigned int *table;
static unsigned int core_calls, core_irqs_disabled, core_online_cpus;
static int suspend_result;
static atomic_t tried = ATOMIC_INIT(0);
static struct task_struct *owner;

module_param_named(ttbcr, running.ttbcr, uint, 0444);
module_param_named(ttbr_flags, running.ttbr_flags, uint, 0444);
module_param_named(sctlr, running.sctlr, uint, 0444);
module_param_named(prrr, running.prrr, uint, 0444);
module_param_named(nmrr, running.nmrr, uint, 0444);
module_param_named(dacr, running.dacr, uint, 0444);
module_param_named(pgd_sampled, running.pgd_sampled, uint, 0444);
module_param_named(identity_ranges, running.identity_ranges, uint, 0444);
module_param_named(core_ttbcr, core.ttbcr, uint, 0444);
module_param_named(core_ttbr_flags, core.ttbr_flags, uint, 0444);
module_param_named(core_sctlr, core.sctlr, uint, 0444);
module_param_named(core_prrr, core.prrr, uint, 0444);
module_param_named(core_nmrr, core.nmrr, uint, 0444);
module_param_named(core_dacr, core.dacr, uint, 0444);
module_param_named(core_pgd_sampled, core.pgd_sampled, uint, 0444);
module_param_named(core_identity_ranges, core.identity_ranges, uint, 0444);
module_param(core_calls, uint, 0444);
module_param(core_irqs_disabled, uint, 0444);
module_param(core_online_cpus, uint, 0444);
module_param(suspend_result, int, 0444);

static void sample_page_table(struct table_sample *sample)
{
    unsigned int ttbr, physical, index;

    preempt_disable();
    asm volatile("mrc p15, 0, %0, c2, c0, 2" : "=r" (sample->ttbcr));
    asm volatile("mrc p15, 0, %0, c2, c0, 0" : "=r" (ttbr));
    asm volatile("mrc p15, 0, %0, c1, c0, 0" : "=r" (sample->sctlr));
    asm volatile("mrc p15, 0, %0, c10, c2, 0" : "=r" (sample->prrr));
    asm volatile("mrc p15, 0, %0, c10, c2, 1" : "=r" (sample->nmrr));
    asm volatile("mrc p15, 0, %0, c3, c0, 0" : "=r" (sample->dacr));

    physical = ttbr & ~(PW4_PGD_BYTES - 1u);
    sample->ttbr_flags = ttbr & (PW4_PGD_BYTES - 1u);
    if (!sample->ttbcr && (sample->sctlr & 1u) &&
        physical >= PW4_RAM_BASE && physical <= PW4_RAM_END - PW4_PGD_BYTES &&
        pfn_valid(physical >> PAGE_SHIFT) && pfn_valid((physical + PW4_PGD_BYTES - 1u) >> PAGE_SHIFT) &&
        !probe_kernel_read(table, phys_to_virt(physical), PW4_PGD_BYTES))
        sample->pgd_sampled = 1;
    preempt_enable();

    if (sample->pgd_sampled) {
        for (index = 0; index < ARRAY_SIZE(planned_regions); ++index)
            if (pw4_identity_range(table, planned_regions[index]))
                sample->identity_ranges |= 1u << index;
    }
}

static int sample_core_suspend(void)
{
    if (READ_ONCE(owner) != current)
        return 0;
    ++core_calls;
    /* ARM can return the CPSR IRQ mask (0x80), not a normalized Boolean. */
    core_irqs_disabled = !!irqs_disabled();
    core_online_cpus = num_online_cpus();
    if (core_irqs_disabled && core_online_cpus == 1)
        sample_page_table(&core);
    if (core.pgd_sampled && core.identity_ranges == (1u << ARRAY_SIZE(planned_regions)) - 1u) {
        sample_dma_and_cache(&core);
#ifdef RAM_REHEARSAL
        audit_rehearsal(table);
#endif
#ifdef RAM_BOOT
        if (ram_boot_requested)
            boot_rehearsed_ram();
#endif
    }
    /* suspend_enter() reaches the platform sleep entry only on success. */
    return -ECANCELED;
}

static struct syscore_ops probe_syscore_ops = { .suspend = sample_core_suspend };

static ssize_t run_core_test(struct file *file, const char __user *data, size_t bytes, loff_t *offset)
{
    char value;

    if (!capable(CAP_SYS_ADMIN))
        return -EPERM;
    if (bytes != 1 || copy_from_user(&value, data, 1))
        return -EINVAL;
#ifdef RAM_BOOT
    if (value != '1' && value != '2')
        return -EINVAL;
#else
    if (value != '1')
        return -EINVAL;
#endif
    if (online_cpus != 1 || possible_cpus != 1 || !running.pgd_sampled ||
        running.identity_ranges != (1u << ARRAY_SIZE(planned_regions)) - 1u)
        return -EOPNOTSUPP;
#ifdef RAM_PAYLOAD_BYTES
    if (!smp_load_acquire(&ram_verified))
        return -EOPNOTSUPP;
#endif
    if (atomic_cmpxchg(&tried, 0, 1))
        return -EBUSY;

#ifdef RAM_REHEARSAL
    suspend_result = prepare_rehearsal();
    if (suspend_result)
        return bytes;
    sample_usb_before_core();
#endif
#ifdef RAM_BOOT
    ram_boot_requested = value == '2';
    if (ram_boot_requested) {
        suspend_result = await_usb_session_end();
        if (suspend_result)
            return bytes;
    }
#endif
    WRITE_ONCE(owner, current);
    suspend_result = pm_suspend(PM_SUSPEND_MEM);
    WRITE_ONCE(owner, NULL);
    return bytes;
}

static const struct file_operations probe_fops = {
    .owner = THIS_MODULE,
    .write = run_core_test,
    .llseek = no_llseek,
};

static struct miscdevice core_device = {
    .minor = MISC_DYNAMIC_MINOR,
    .name = "readom-pw4-core-test",
    .fops = &probe_fops,
    .mode = 0600,
};

static int __init readom_pw4_probe_init(void)
{
    struct device_node *node;
    u32 memory[2];
    int error;

    if (strcmp(init_utsname()->release, "4.1.15-lab126") ||
        strcmp(init_utsname()->version, "#1 SMP PREEMPT Fri Feb 10 03:39:26 UTC 2023") ||
        !of_machine_is_compatible("amzn,imx6sll-rex") ||
        !of_machine_is_compatible("fsl,imx6sll"))
        return -ENODEV;

    node = of_find_node_by_path("/mwan");
    if (node) {
        of_node_put(node);
        return -ENODEV;
    }

    node = of_find_node_by_path("/memory");
    if (!node)
        return -ENODEV;
    error = of_property_read_u32_array(node, "reg", memory, ARRAY_SIZE(memory));
    of_node_put(node);
    if (error || memory[0] != PW4_RAM_BASE || memory[1] != PW4_RAM_END - PW4_RAM_BASE ||
        PHYS_OFFSET != PAGE_OFFSET || PHYS_OFFSET != PW4_RAM_BASE)
        return -ENODEV;

    online_cpus = num_online_cpus();
    possible_cpus = num_possible_cpus();
    table = kmalloc(PW4_PGD_BYTES, GFP_KERNEL | __GFP_NORETRY | __GFP_NOWARN);
    if (!table)
        return -ENOMEM;
    if (online_cpus == 1 && possible_cpus == 1)
        sample_page_table(&running);
#ifdef RAM_PAYLOAD_BYTES
    error = register_ram_stage();
    if (error) {
        kfree(table);
        return error;
    }
#endif
    map_dma_probe();
    register_syscore_ops(&probe_syscore_ops);
    error = misc_register(&core_device);
    if (error) {
        unregister_syscore_ops(&probe_syscore_ops);
        unmap_dma_probe();
#ifdef RAM_PAYLOAD_BYTES
        unregister_ram_stage();
#endif
        kfree(table);
        return error;
    }
    return 0;
}

static void __exit readom_pw4_probe_exit(void)
{
    misc_deregister(&core_device);
    unregister_syscore_ops(&probe_syscore_ops);
    unmap_dma_probe();
#ifdef RAM_PAYLOAD_BYTES
    unregister_ram_stage();
#endif
    kfree(table);
}

module_init(readom_pw4_probe_init);
module_exit(readom_pw4_probe_exit);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Readom PW4 suspend dry-run probe for page tables, DMA and cache state");
