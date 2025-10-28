set(MODULE_NAME sdhci_fbb)
set(LIST_MOD_SOURCES
    sdhci_nebula.c
    nebula_intf.c
    adapter/nebula_fmea.c
    adapter/nebula_adapter.c
    adapter/nebula_quick.c
    platform/platform_comm.c
    platform/sdhci_${CONFIG_CHIP_NAME}.c
    dfx/nebula_dfx.c
    dfx/mci_proc.c
)

set(LIST_MOD_PRIVATE_INC
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/dfx
    ${CMAKE_CURRENT_SOURCE_DIR}/adapter
    ${CMAKE_CURRENT_SOURCE_DIR}/platform
    ${CONFIG_LINUX_KERNEL_DIR}/drivers/mmc/host
    ${CONFIG_LINUX_KERNEL_DIR}/drivers/mmc/core
)

list(APPEND LIST_MOD_PRIVATE_DEF 'SDHCI_NEBULA_KERNEL_VERSION=\"MMC_KERNEL 1.0.1\"')
list(APPEND LIST_MOD_PUBLIC_DEF CONFIG_LINUX_DRV_FBB_MMC)

build_kernel_module()
