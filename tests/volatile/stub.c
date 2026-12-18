int read_volatile_int(const volatile int *p) { return *p; }
void write_volatile_int(volatile int *p, int v) { *p = v; }
