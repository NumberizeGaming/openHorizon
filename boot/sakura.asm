; openHorizon - the Sakura pieces, built into the kernel for the install command
section .rodata
global g_sakura_mbr, g_sakura_mbr_end, g_sakura_vbr, g_sakura_loader
g_sakura_mbr:     incbin "sakura-mbr.bin"
g_sakura_mbr_end:
g_sakura_vbr:     incbin "sakura-vbr.bin"
g_sakura_loader:  incbin "sakura-loader.bin"
