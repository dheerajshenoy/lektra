/* Record the start time, then become the viewer.
 * usage: launch <file> <program> [args...] */
#include <stdio.h>
#include <time.h>
#include <unistd.h>

int main(int argc, char **argv)
{
    if (argc < 3)
        return 2;
    FILE *f = fopen(argv[1], "w");
    if (!f)
        return 2;
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    fprintf(f, "%lld %d\n", ts.tv_sec * 1000000000LL + ts.tv_nsec, getpid());
    fclose(f);
    execvp(argv[2], argv + 2);
    perror("execvp");
    return 127;
}
