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
    asset btn_cross, "assets/controls/vecport_btn_cross.png"
    asset btn_circle, "assets/controls/vecport_btn_circle.png"
    asset btn_triangle, "assets/controls/vecport_btn_triangle.png"
    asset btn_square, "assets/controls/vecport_btn_square.png"
    asset btn_dpad_up, "assets/controls/vecport_btn_dpad_up.png"
    asset btn_dpad_down, "assets/controls/vecport_btn_dpad_down.png"
    asset btn_dpad_left, "assets/controls/vecport_btn_dpad_left.png"
    asset btn_dpad_right, "assets/controls/vecport_btn_dpad_right.png"
    asset btn_start, "assets/controls/vecport_btn_start.png"
    asset btn_select, "assets/controls/vecport_btn_select.png"
    asset btn_l, "assets/controls/vecport_btn_l.png"
    asset btn_r, "assets/controls/vecport_btn_r.png"

    .section .note.GNU-stack, "", %progbits
