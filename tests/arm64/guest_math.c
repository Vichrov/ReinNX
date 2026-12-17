extern int isgraph(int);
extern float nearbyintf(float);
static volatile int constructors;
__attribute__((constructor)) static void count_start(void) { ++constructors; }
int check_math(void) {
    return constructors == 1 && isgraph('A') && !isgraph(' ') &&
           nearbyintf(2.5f) == 2.0f && nearbyintf(3.5f) == 4.0f;
}
