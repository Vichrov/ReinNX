int probe_seed = 10;
static int *const seed_address = &probe_seed;
int probe_multiply(int n) { return (*seed_address) * n; }
