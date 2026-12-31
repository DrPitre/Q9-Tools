/* Compatibility entry point for Q9 launchers that still call fbrowse. */
#include <stdio.h>
#include <programs/user.h>

int main(int argc, char **argv)
{
    if (argc > 2) {
        fputs("Usage: gshell [volume-or-folder] <>>>/w &\r\n", stderr);
        return 1;
    }
    char parameters[258] = "";
    int size = argc == 2 ? snprintf(parameters, sizeof parameters, "\"%s\"", argv[1]) : 0;
    if (size < 0 || (size_t)size >= sizeof parameters)
        return 1;
    struct q9a_fork_request request = {
        .mod_name = (uintptr_t)"gshell",
        .params = (uintptr_t)parameters,
        .param_size = (uint32_t)size,
        .path_count = 3,
    };
    chain_program(&request);
}
