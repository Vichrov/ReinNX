extern int probe_multiply(int), probe_seed;
static volatile int bonus;
static int *seed_ref=&probe_seed;
int probe_optional(void) __attribute__((weak));
__attribute__((constructor)) static void set_bonus(void) { bonus=2; }
int rein_probe(void) { return probe_multiply(3) + *seed_ref + bonus + (probe_optional ? probe_optional() : 0); }
