#ifndef X86SIM_EXECUTABLE_PATH_H
#define X86SIM_EXECUTABLE_PATH_H

// The Linux path of a process's Mach-O executable as darlingserver has it, terminated (and cut off) at `size`.
// 0, a positive BSD errno (ESRCH: no such process), or a negative Linux one when the call itself failed.
int executable_path(int pid, char* path, unsigned long size);

#endif
