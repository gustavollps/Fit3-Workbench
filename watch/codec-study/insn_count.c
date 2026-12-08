/* Host-only study tool: count instructions executed by a child process with ptrace single-step (perf is not permitted here).
   Usage: insn_count PROG ARGS...  -> prints the number of instructions executed. */
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <sys/ptrace.h>
#include <sys/wait.h>
int main(int argc, char **argv) {
    pid_t p = fork(); int st; unsigned long long n = 0;
    if (!p) { ptrace(PTRACE_TRACEME, 0, 0, 0); execv(argv[1], argv + 1); _exit(127); }
    waitpid(p, &st, 0);
    while (WIFSTOPPED(st)) { n++; ptrace(PTRACE_SINGLESTEP, p, 0, 0); waitpid(p, &st, 0); }
    printf("%llu\n", n); return 0;
}
