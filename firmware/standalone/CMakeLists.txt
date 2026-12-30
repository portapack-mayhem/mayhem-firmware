cmake_minimum_required(VERSION 3.16)

project(standalone_apps)

add_subdirectory(pacman)
add_subdirectory(digitalrain)
add_subdirectory(cw_studio)
#add_subdirectory(wfm_rx) #baseband example
#see mdk for nicer baseband support

add_custom_target(
	standalone_apps
	DEPENDS pacman_app digitalrain_app cw_studio_app #wfm_rx_app wfm_rx_bb
)

