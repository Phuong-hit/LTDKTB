// SPDX-License-Identifier: GPL-2.0
/*
 * BIEN THE CO Y GAY LOI - chi dung de chung minh bo test phat hien loi.
 * read()/write() goi wait_event_interruptible() khi VAN GIU dev->lock,
 * trong khi tien trinh danh thuc can chinh khoa do -> treo (deadlock).
 */
#define SBPIPE_BUG_SLEEPLOCK 1
#include "sbpipe.c"
