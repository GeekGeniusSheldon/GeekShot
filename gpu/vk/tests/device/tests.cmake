# The device's checks (tests/README.md): what each PC gets by being what it is, and the cooperative-matrix probe.
ls_test(device_policy SOURCES device_policy.cpp CUTS maxwell_bc4_hook NO_DOCTEST NEEDS vulkan_headers INCLUDES "${REPO}/gpu/vk"
        FLAGS -w)
ls_test(coopmat_probe_failures SOURCES coopmat_probe_failures.cpp CUTS coopmat_probe NO_DOCTEST NEEDS vulkan_headers
        FLAGS -Wno-missing-field-initializers -Wno-unused-parameter WARN)
ls_test(gcn_mesh_shared_warp SOURCES gcn_mesh_shared_warp.cpp CUTS gcn_shared_warp_wanted NEEDS vulkan_headers
        INCLUDES "${REPO}/gpu/vk" FLAGS -O1 -Wall)
ls_test(gpu_arch SOURCES gpu_arch.cpp INCLUDES "${REPO}/gpu/vk" FLAGS -O1 WARN)
ls_test(gpu_choice SOURCES gpu_choice.cpp WARN)
ls_test(deck_gpu_clock SOURCES deck_gpu_clock.cpp NEEDS linux WARN)
ls_test(gpu_clock SOURCES gpu_clock.cpp CUTS gpu_clock_rules gpu_clock_waits INCLUDES "${REPO}/gpu/vk" WARN)
ls_test(gpu_clock_old_drm SOURCES gpu_clock.cpp CUTS gpu_clock_rules gpu_clock_waits DEFINES OLD_DRM NEEDS linux
        INCLUDES "${REPO}/gpu/vk" WARN)
# (vk_gpu_clock.cpp's system calls recorded: --wrap reaches std::thread's pthread_create only with libstdc++ linked in)
set(gpu_clock_wraps -static-libstdc++ -static-libgcc)
foreach(w open fstat ioctl close fopen fgets fclose openat open64 creat read write pread pwrite dup dup2 dup3 fcntl syscall
          fopen64 fdopen freopen fread fgetc getc getline fstatat stat lstat access faccessat euidaccess eaccess statx readlink
          readlinkat opendir realpath lseek lseek64 fsync fdatasync ftruncate readv writev flock stat64 lstat64 fstat64 fstatat64
          __xstat __xstat64 __lxstat __lxstat64 __fxstat __fxstat64 __fxstatat __fxstatat64 clock_nanosleep usleep sleep
          pthread_create clock_gettime nanosleep readdir closedir fdopendir readdir64 scandir)
  list(APPEND gpu_clock_wraps "-Wl,--wrap=${w}")
endforeach()
ls_test(gpu_clock_device SOURCES gpu_clock_device.cpp CUTS gpu_clock_device NO_DOCTEST NEEDS linux INCLUDES "${REPO}/gpu/vk"
        LIBS ${gpu_clock_wraps} FLAGS -O0 -U_FORTIFY_SOURCE -Wall)
ls_test(gpu_clock_device_old_drm SOURCES gpu_clock_device.cpp CUTS gpu_clock_device NO_DOCTEST NEEDS linux
        INCLUDES "${REPO}/gpu/vk" LIBS ${gpu_clock_wraps} DEFINES OLD_DRM FLAGS -O0 -U_FORTIFY_SOURCE -Wall)
# (batch 15-16: the PCIe link's rules and probe)
ls_test(pcie_link SOURCES pcie_link.cpp WARN)
# (left-1: the queues' global priority, its rules and create_device's use of them)
ls_test(queue_priority SOURCES queue_priority.cpp NO_DOCTEST CUTS qp_priority qp_made INCLUDES "${REPO}/gpu/vk" NEEDS vulkan_headers FLAGS -O1 -Wall)
# (batch 25-26: the translation's vendor fixes; the driver left to the system's loader)
ls_test(vendor_fixes SOURCES vendor_fixes.cpp NEEDS vulkan_headers INCLUDES "${REPO}/gpu/vk" FLAGS -O1 WARN)
ls_test(driver_choice SOURCES driver_choice.cpp CUTS driver_choice_load_global FLAGS -Wno-unused-function WARN)
# (batch 27-28)
ls_test(host_resolver SOURCES host_resolver.cpp CUTS device_load_global FLAGS -Wno-unused-function WARN)
