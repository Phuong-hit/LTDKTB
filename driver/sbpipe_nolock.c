// SPDX-License-Identifier: GPL-2.0
/*
 * BIEN THE CO Y GAY LOI - chi dung de chung minh bo test phat hien loi.
 * Toan bo mutex bi bo: read/write/open/release cap nhat head, count,
 * nwriters ma khong co khoa -> race condition.
 */
#define SBPIPE_BUG_NOLOCK 1
#include "sbpipe.c"
