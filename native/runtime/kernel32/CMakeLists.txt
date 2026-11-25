# Placeholder: the kernel32 module owner replaces this file and stub.c.
add_library(sab_kernel32 STATIC stub.c)
target_link_libraries(sab_kernel32 PUBLIC sab_headers)
