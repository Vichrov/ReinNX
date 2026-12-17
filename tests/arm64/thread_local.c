__thread int seed = 5;
int tls_probe(void) { return ++seed; }
