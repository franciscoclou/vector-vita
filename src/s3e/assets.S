/* The port's images (src/assets), linked in for assets.c. Paths are found
 * through the -I src include path. */
    .section .rodata.vec_assets, "a"

    .macro asset name, file
    .balign 4
    .global vec_asset_\name, vec_asset_\name\()_end
vec_asset_\name:
    .incbin "\file"
vec_asset_\name\()_end:
    .endm

    asset banner_overlay, "assets/banner_overlay.png"

    .section .note.GNU-stack, "", %progbits
