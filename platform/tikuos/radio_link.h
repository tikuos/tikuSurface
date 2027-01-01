/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * radio_link.h - The radio's connection on TikuOS
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef SURFACE_RADIO_LINK_H_
#define SURFACE_RADIO_LINK_H_

/** @brief Start the process that moves the radio's stream. It sleeps while
 *         no station is wanted. */
void surface_radio_link_start(void);

#endif /* SURFACE_RADIO_LINK_H_ */
