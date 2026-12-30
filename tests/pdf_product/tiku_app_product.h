/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * tiku_app_product.h - The names Stomme's PDF reader takes from the
 *                      applications' header of this name, for a host
 *                      test built without the applications tree.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef TEST_PDF_APP_PRODUCT_H
#define TEST_PDF_APP_PRODUCT_H

#define TIKU_PRODUCT_PDF_NAME "TikuPDF"
#define TIKU_PRODUCT_PDF_TITLE_FORMAT "TikuPDF - %.140s"
#define TIKU_PRODUCT_PDF_RECENT_MAGIC "TikuPDF recent 1"
#define TIKU_PRODUCT_PDF_RECENT_PATH "%s/TikuPDFRecent"
#define TIKU_PRODUCT_PDF_BOOKMARK_PATH "%s/TikuPDFBookmarks"
#define TIKU_PRODUCT_PDF_TIKU_PDF_RECENT "TIKU_PDF_RECENT"
#define TIKU_PRODUCT_PDF_TIKU_PDF_BOOKMARKS "TIKU_PDF_BOOKMARKS"
#define TIKU_PRODUCT_PDF_DAMAGE_MESSAGE "That PDF is damaged."
#define TIKU_PRODUCT_PDF_ENCRYPTION_MESSAGE "That PDF is encrypted."
#define TIKU_PRODUCT_PDF_THAT_IS_NOT_A_KEY_TIKUPDF_READS_AN_RSA_KEY_IN_A_P12_PFX "That is not a key: "

/** @brief The reader draws its toolbar without the applications' icons. */
static inline void tiku_app_product_register_icons(void) {}

#endif /* TEST_PDF_APP_PRODUCT_H */
