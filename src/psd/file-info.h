#pragma once

/* PSD image resources omitted by File Information filtering. The full
 * writer regenerates the thumbnail and can supply a fields-only XMP packet.
 * Paths, slice links and embedded documents remain editable content. */
static inline int oma_psd_file_info_resource(unsigned id)
{
  switch (id) {
    case 1008: /* legacy caption/comment */
    case 1028: /* IPTC */
    case 1033: /* old thumbnail */
    case 1034: /* copyright marker */
    case 1035: /* File Information URL */
    case 1036: /* thumbnail; do not carry a possibly stale original preview */
    case 1040: /* legacy watermark marker, not painted watermark pixels */
    case 1051: /* workflow URL */
    case 1058: /* Exif 1, including embedded Exif thumbnail */
    case 1059: /* Exif 3 */
    case 1060: /* XMP, including unfamiliar namespaces */
    case 1061: /* IPTC/caption digest becomes stale after removal */
    case 1086: /* automatic-save pathname */
    case 1087: /* automatic-save format */
    case 8000: /* photo workflow metadata */
      return 1;
    default:
      return 0;
  }
}
