/* SPDX-License-Identifier: GPL-2.0-only */
/* Put a payload into an img3 container, the format iBEC loads. Pure
 * computation; shared by the iOS helper and the host tests.
 *
 * The template is an img3 of the wanted type whose tags are kept, in order,
 * except that the DATA tag receives the payload and any KBAG tag is dropped:
 * the payload is plaintext, and iBEC started from iOS cannot decrypt. */
#ifndef NERVES_IMG3_H
#define NERVES_IMG3_H

/* The size of the result, or 0 if the template is not a usable img3. */
unsigned long img3_wrapped_size(const unsigned char *template_image, unsigned long template_size,
                                unsigned long payload_size);

/* Writes the container to out, which holds img3_wrapped_size() bytes.
 * Returns 0, or -1 if the template is not a usable img3. */
int img3_wrap(const unsigned char *template_image, unsigned long template_size,
              const unsigned char *payload, unsigned long payload_size, unsigned char *out);
#endif
