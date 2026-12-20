/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * tsb_fixtures.c - Bench fixture package module
 *
 * The module of the tsb-fixtures package.  The package is installed for its
 * resources, which the fixture source serves; its application does not start.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include "tiku_app.h"

/** @brief Refuse to start: the package holds resources only. */
static int start(void **state, const tiku_app_services_t *services)
{
    (void)state;
    (void)services;
    return -1;
}

static const tiku_app_descriptor_t app = {
    .id = "tsb-fixtures", .name = "Bench fixtures", .start = start
};

const tiku_app_export_t tiku_app_v1 = { TIKU_APP_ABI, sizeof app, &app };
