__attribute__((noinline)) int add3(int a, int b) { return a + b * 3; }
float f(float a, float b) { return a * b + 1.0f; }
void _start(void) { volatile int* p = (int*)0xCC00F000; int x = add3(*p, 5); *(volatile int*)0x80005000 = x; for(;;){} }
