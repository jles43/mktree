#include "unity.h"
#include "internal.h"

/* CRC-32 has no persistent state to initialize. */
void setUp(void)
{
}

/* No resources are retained between tests. */
void tearDown(void)
{
}

/* Compare one-shot and incremental CRC with the standard check value. */
static void crc_vectors(void)
{
    uint32_t crc = crc32_update(0, "1234", 4);

    TEST_ASSERT_EQUAL_HEX32(0, crc32_update(0, NULL, 0));
    TEST_ASSERT_EQUAL_HEX32(0xcbf43926UL, crc32_update(crc, "56789", 5));
    TEST_ASSERT_EQUAL_HEX32(0xcbf43926UL, crc32_update(0, "123456789", 9));
}

/* Run the CRC checks and propagate failures to the shell. */
int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(crc_vectors);
    return UNITY_END();
}
