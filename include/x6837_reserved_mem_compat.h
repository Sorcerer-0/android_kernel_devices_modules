/* SPDX-License-Identifier: GPL-2.0 */
#ifndef _X6837_RESERVED_MEM_COMPAT_H
#define _X6837_RESERVED_MEM_COMPAT_H

#include <linux/init.h>
#include <linux/of_reserved_mem.h>
#include <linux/version.h>

/* Linux 7.3 passes an operations table and the flattened DT node offset. */
#if LINUX_VERSION_CODE >= KERNEL_VERSION(7, 3, 0)
#define X6837_RESERVEDMEM_OF_DECLARE(name, compat, initfn) \
	static int __init name##_node_init(unsigned long node, \
					 struct reserved_mem *rmem) \
	{ \
		return initfn(rmem); \
	} \
	static const struct reserved_mem_ops name##_rmem_ops = { \
		.node_init = name##_node_init, \
	}; \
	RESERVEDMEM_OF_DECLARE(name, compat, &name##_rmem_ops)
#else
#define X6837_RESERVEDMEM_OF_DECLARE(name, compat, initfn) \
	RESERVEDMEM_OF_DECLARE(name, compat, initfn)
#endif
#endif
