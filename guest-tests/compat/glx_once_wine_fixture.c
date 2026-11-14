#include <pthread.h>
static pthread_once_t control = PTHREAD_ONCE_INIT;
static pthread_once_t nested = PTHREAD_ONCE_INIT;
static int count;
static void init(void);
static void nested_init(void) { pthread_once(&control, init); }
static void init(void) { ++count; pthread_once(&nested, nested_init); }
int wine_once_probe(void) { pthread_once(&control, init); return count; }
