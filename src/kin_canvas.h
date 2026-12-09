/* SPDX-License-Identifier: BSD-3-Clause */
#ifndef AP510_KIN_CANVAS_H
#define AP510_KIN_CANVAS_H

#include "kin_canvas_geometry.h"

/*
 * One canvas geometry for the whole KIN workspace: firmware, desktop and wire
 * headers alias their own names to the canonical values in the include-free
 * geometry header; do not duplicate the numbers (docs/AUDIT_ARCH_DRAFT.md,
 * duplicated-canvas audit).
 */
#define KIN_CANVAS_WIDTH KIN_CANVAS_GEOMETRY_WIDTH
#define KIN_CANVAS_HEIGHT KIN_CANVAS_GEOMETRY_HEIGHT

#endif /* AP510_KIN_CANVAS_H */
