/* SPDX-License-Identifier: BSD-3-Clause */
#ifndef AP510_KIN_CANVAS_GEOMETRY_H
#define AP510_KIN_CANVAS_GEOMETRY_H

/*
 * Canonical panel geometry for KIN: the round 240x240 LCD the device draws
 * and every client mirrors. This header is include-free so the freestanding
 * KDP wire header can use the same authority without an external include
 * path. kin_canvas.h and kdp_protocol.h alias these two values; do not spell
 * the numbers again (docs/AUDIT_ARCH_DRAFT.md, duplicated-canvas audit).
 */
#define KIN_CANVAS_GEOMETRY_WIDTH 240U
#define KIN_CANVAS_GEOMETRY_HEIGHT 240U

#endif /* AP510_KIN_CANVAS_GEOMETRY_H */
