extern int deferred_value(void);
int deferred_call(void) { return deferred_value() + 1; }
