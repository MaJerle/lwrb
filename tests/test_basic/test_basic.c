#include <limits.h>
#include <stdio.h>
#include <string.h>
#include "lwrb/lwrb.h"

/* Create data array and buffer */
uint8_t lwrb_data[8 + 1];
lwrb_t buff;

uint8_t tmp[8];

void
my_buff_evt_fn(lwrb_t* buff, lwrb_evt_type_t type, lwrb_sz_t len) {
    (void)buff;
    (void)len;
    switch (type) {
        case LWRB_EVT_RESET: printf("[EVT] Buffer reset event!\r\n"); break;
        case LWRB_EVT_READ: printf("[EVT] Buffer read event: %d byte(s)!\r\n", (int)len); break;
        case LWRB_EVT_WRITE: printf("[EVT] Buffer write event: %d byte(s)!\r\n", (int)len); break;
        default: break;
    }
}

int
test_run(void) {
    int retval = 0;
    lwrb_sz_t len;

    /* Init buffer */
    lwrb_init(&buff, lwrb_data, sizeof(lwrb_data));

    printf("Read/Write test\r\n");
    {
        uint8_t rw_buff[8];

#define RW_TEST(_w_exp_, _r_exp_, _rw_len_, _rw_exp_len_)                                                              \
    do {                                                                                                               \
        uint8_t is_as_expected = (buff.w_ptr == (_w_exp_) && buff.r_ptr == (_r_exp_) && (_rw_len_) == (_rw_exp_len_)); \
        printf("W ptr: %u, R ptr: %u, R/W len: %u, as_expected: %u\r\n", (unsigned)buff.w_ptr, (unsigned)buff.r_ptr,   \
               (unsigned)(_rw_len_), (unsigned)is_as_expected);                                                        \
        if (!is_as_expected) {                                                                                         \
            printf("Test failed on line %u", (unsigned)__LINE__);                                                      \
            retval = -1;                                                                                               \
        }                                                                                                              \
    } while (0)

        lwrb_reset(&buff);
        len = lwrb_write(&buff, "abc", 3); /* Write 3 bytes */
        RW_TEST(3, 0, len, 3);
        len = lwrb_write(&buff, "abc", 3); /* Write 3 bytes */
        RW_TEST(6, 0, len, 3);
        len = lwrb_read(&buff, rw_buff, 3); /* Read 3 bytes */
        RW_TEST(6, 3, len, 3);
        len = lwrb_read(&buff, rw_buff, 4); /* Read 4 bytes */
        RW_TEST(6, 6, len, 3);

        len = lwrb_write(&buff, "abc", 3); /* Write 3 bytes -> buffer should go over */
        RW_TEST(0, 6, len, 3);

#undef RW_TEST
    }

    printf("Read/Write extended test\r\n");
    {
        uint8_t rw_buff[8];
        lwrb_sz_t written, read;
        uint8_t success;

#define RW_TEST(_w_exp_, _r_exp_, _success_, _rw_len_, _rw_exp_len_)                                                   \
    do {                                                                                                               \
        uint8_t is_as_expected = (buff.w_ptr == (_w_exp_) && buff.r_ptr == (_r_exp_) && (_rw_len_) == (_rw_exp_len_)); \
        printf("W ptr: %u, R ptr: %u, R/W success: %u, R/W len: %u, as_expected: %u\r\n", (unsigned)buff.w_ptr,        \
               (unsigned)buff.r_ptr, (unsigned)(_success_), (unsigned)(_rw_len_), (unsigned)is_as_expected);           \
        if (!is_as_expected) {                                                                                         \
            printf("Test failed on line %u", (unsigned)__LINE__);                                                      \
            retval = -1;                                                                                               \
        }                                                                                                              \
    } while (0)

        lwrb_reset(&buff);
        written = 0;
        success = lwrb_write_ex(&buff, "abcdefg", 7, &written, LWRB_FLAG_WRITE_ALL); /* Write all bytes */
        RW_TEST(7, 0, success, written, 7);
        success = lwrb_read_ex(&buff, rw_buff, 3, &read, LWRB_FLAG_READ_ALL); /* Read 3 bytes only */
        printf("RW FULL READ: %u, as_expected: %u\r\n", (unsigned)success, (unsigned)(success == 1));
        RW_TEST(7, 3, success, written, 7);

        /* This one shall failed, not enough memory available */
        success = lwrb_write_ex(&buff, "abcdefg", 7, &written, LWRB_FLAG_WRITE_ALL); /* Write all bytes */
        printf("RW FULL WRITE: %u, as_expected: %u\r\n", (unsigned)success, (unsigned)(success == 0));

        /* Read few more bytes to allow full write */
        success = lwrb_read_ex(&buff, rw_buff, 3, &read, LWRB_FLAG_READ_ALL); /* Read 3 bytes only */
        printf("RW FULL READ: %u, as_expected: %u\r\n", (unsigned)success, (unsigned)(success == 1));

        /* Now it should go through */
        success = lwrb_write_ex(&buff, "abcdefg", 7, &written, LWRB_FLAG_WRITE_ALL); /* Write all bytes */
        printf("RW FULL WRITE: %u, as_expected: %u\r\n", (unsigned)success, (unsigned)(success == 1));

#undef RW_TEST
    }

    printf("Overwrite test\r\n");
    {
#define OVERWRITE_TEST(_exp_content_, _exp_len_)                                                                       \
    do {                                                                                                               \
        len = lwrb_peek(&buff, 0, tmp, buff.size);                                                                     \
        uint32_t is_as_expected = (strncmp((_exp_content_), (const void*)tmp, len) == 0 && len == (_exp_len_));        \
        printf("overwrite data read: %.*s, len: %u, as_expected: %u\r\n", (int)len, tmp, (unsigned)len,                \
               (unsigned)is_as_expected);                                                                              \
        if (!is_as_expected) {                                                                                         \
            printf("Test failed on line %u", (unsigned)__LINE__);                                                      \
            retval = -1;                                                                                               \
        }                                                                                                              \
    } while (0)

        /* Test overwrite */
        lwrb_reset(&buff);
        lwrb_write(&buff, "abcdef", 6); /* Initial data */
        OVERWRITE_TEST("abcdef", 6);

        lwrb_overwrite(&buff, "0", 1);
        OVERWRITE_TEST("abcdef0", 7);

        lwrb_overwrite(&buff, "1", 1);
        OVERWRITE_TEST("abcdef01", 8);

        lwrb_overwrite(&buff, "2", 1);
        OVERWRITE_TEST("bcdef012", 8);

        lwrb_overwrite(&buff, "3", 1);
        OVERWRITE_TEST("cdef0123", 8);

        lwrb_overwrite(&buff, "4", 1);
        OVERWRITE_TEST("def01234", 8);

        lwrb_overwrite(&buff, "5", 1);
        OVERWRITE_TEST("ef012345", 8);

        /* Bigger write which will completely change the buffer structure */
        lwrb_overwrite(&buff, "lwrb_new_test_structure", 23);
        OVERWRITE_TEST("tructure", 8);
#undef OVERWRITE_TEST
    }

    printf("Move test\r\n");
    {
#define MOVE_TEST(_exp_content_, _exp_move_len_, _exp_buff_len_)                                                       \
    do {                                                                                                               \
        lwrb_sz_t move_len;                                                                                            \
        move_len = lwrb_move(&dst, &src);                                                                              \
        len = lwrb_peek(&dst, 0, tmp, dst.size);                                                                       \
                                                                                                                       \
        uint32_t is_as_expected = (strncmp((_exp_content_), (const void*)tmp, len) == 0                                \
                                   && move_len == (_exp_move_len_) && len == (_exp_buff_len_));                        \
        printf("move data: len: %d, dest data: %.*s, as_expected: %u\r\n", (int)len, (int)len, tmp,                    \
               (unsigned)is_as_expected);                                                                              \
        if (!is_as_expected) {                                                                                         \
            printf("Test failed on line %u", (unsigned)__LINE__);                                                      \
            retval = -1;                                                                                               \
        }                                                                                                              \
    } while (0)

        lwrb_t src, dst;
        uint8_t src_data[16], dst_data[8];
        lwrb_init(&src, src_data, sizeof(src_data));
        lwrb_init(&dst, dst_data, sizeof(dst_data));

        lwrb_reset(&src);
        lwrb_reset(&dst);
        lwrb_write(&src, "012345", 6);
        MOVE_TEST("012345", 6, 6);

        lwrb_reset(&src);
        lwrb_reset(&dst);
        lwrb_write(&src, "0123456789ABCDEF", 16);
        MOVE_TEST("0123456", 7, 7);

        lwrb_reset(&src);
        lwrb_reset(&dst);
        lwrb_write(&src, "0123456789ABCDEF", 16);
        lwrb_write(&dst, "TT", 2);
        MOVE_TEST("TT01234", 5, 7);

#undef MOVE_TEST
    }

    (void)len;

    printf("Find test\r\n");
    {
#define FIND_TEST(_bts_, _bts_len_, _start_offset_, _exp_result_)                                                      \
    do {                                                                                                               \
        lwrb_sz_t found_idx;                                                                                           \
        uint8_t found;                                                                                                 \
        found = lwrb_find(&buff, (_bts_), (_bts_len_), (_start_offset_), &found_idx);                                  \
                                                                                                                       \
        uint32_t is_as_expected = (!!found == !!(_exp_result_));                                                       \
        printf("Find \"%s\" (len %d), start_offset: %d, found_index: %d; Found: %d; As expected: %d\r\n", (_bts_),     \
               (_bts_len_), (_start_offset_), (int)found_idx, (int)found, (int)is_as_expected);                        \
        if (!is_as_expected) {                                                                                         \
            printf("Test failed on line %u", (unsigned)__LINE__);                                                      \
            retval = -1;                                                                                               \
        }                                                                                                              \
    } while (0)

        /* Prepare buffer and write data */
        lwrb_reset(&buff);
        lwrb_write(&buff, "12345678", 8);

        FIND_TEST("123", 3, 0, 1); /* Must find it */
        FIND_TEST("456", 3, 0, 1); /* Must find it */
        FIND_TEST("123", 3, 1, 0); /* Must not find it - start offset is later */
        FIND_TEST("678", 3, 0, 1);

        /* Restart by setting write and read as empty with offset */
        buff.w_ptr = 6;
        buff.r_ptr = 6;
        lwrb_write(&buff, "12345678", 8);

        FIND_TEST("123", 3, 0, 1); /* Must find it */
        FIND_TEST("456", 3, 0, 1); /* Must find it */
        FIND_TEST("123", 3, 1, 0); /* Must not find it - start offset is later */

        /* Restart by setting write and read as empty with offset */
        /* This should generate data for search in overflow mode */
        buff.w_ptr = 8;
        buff.r_ptr = 8;
        lwrb_write(&buff, "12345678", 8);

        FIND_TEST("1234", 3, 0, 1); /* Must find it */
        FIND_TEST("4567", 3, 0, 1); /* Must find it */
        FIND_TEST("1234", 3, 1, 0); /* Must not find it - start offset is later */

#undef FIND_TEST
    }

    /* An overflowing length + offset must be rejected before reading either buffer. */
    {
        uint8_t storage[9];
        lwrb_t search_buff;
        lwrb_sz_t found_idx = 99;
        lwrb_init(&search_buff, storage, sizeof(storage));
        lwrb_write(&search_buff, "12345678", 8);
        if (lwrb_find(&search_buff, "1", ULONG_MAX - 31, 32, &found_idx) != 0 || found_idx != 0) {
            printf("Overflowing search range was accepted\r\n");
            retval = -1;
        }
        found_idx = 99;
        if (lwrb_find(&search_buff, "1", ULONG_MAX, 1, &found_idx) != 0 || found_idx != 0) {
            printf("Overflowing search length was accepted\r\n");
            retval = -1;
        }
    }

    /* Extended lwrb_find coverage: multi-segment wrap, wrap-spanning needle, single-byte, repeated prefixes */
    {
        uint8_t storage[65];
        uint8_t payload[64];
        lwrb_t srb;
        lwrb_sz_t idx = 99;

        lwrb_init(&srb, storage, sizeof(storage));
        srb.r_ptr = 50;
        srb.w_ptr = 50;
        memset(payload, 'A', sizeof(payload));
        /* Wrap boundary in logical coordinates is at offset 65 - 50 = 15 */
        memcpy(payload + 13, "WXYQZ", 5); /* Spans physical [63, 64, 0, 1, 2] */
        memcpy(payload + 30, "AAAB", 4);  /* Exercises a mismatch after a common prefix */
        memcpy(payload + 50, "\r\n", 2);  /* 2-byte delimiter in segment 2 */
        memcpy(payload + 60, "AAAB", 4);  /* Duplicate later match to verify earliest */
        payload[40] = 'C';                /* Repeated first and last bytes around a distinct middle byte */
        lwrb_write(&srb, payload, sizeof(payload));

        if (lwrb_find(&srb, "ACA", 3, 0, &idx) != 1 || idx != 39) {
            printf("Middle-byte search failed (idx=%lu)\r\n", (unsigned long)idx);
            retval = -1;
        }
        if (lwrb_find(&srb, "WXYQZ", 5, 0, &idx) != 1 || idx != 13) {
            printf("Wrap-spanning lwrb_find failed (idx=%lu)\r\n", (unsigned long)idx);
            retval = -1;
        }
        if (lwrb_find(&srb, "WXYRZ", 5, 0, &idx) != 0 || idx != 0) {
            printf("Wrap-spanning mismatch lwrb_find failed (idx=%lu)\r\n", (unsigned long)idx);
            retval = -1;
        }
        if (lwrb_find(&srb, "AAAB", 4, 0, &idx) != 1 || idx != 30) {
            printf("Repeated prefix lwrb_find failed (idx=%lu)\r\n", (unsigned long)idx);
            retval = -1;
        }
        if (lwrb_find(&srb, "AAAB", 4, 31, &idx) != 1 || idx != 60) {
            printf("Repeated prefix with start_offset failed (idx=%lu)\r\n", (unsigned long)idx);
            retval = -1;
        }
        if (lwrb_find(&srb, "\r\n", 2, 0, &idx) != 1 || idx != 50) {
            printf("2-byte wrapped lwrb_find failed (idx=%lu)\r\n", (unsigned long)idx);
            retval = -1;
        }
        if (lwrb_find(&srb, "\n", 1, 0, &idx) != 1 || idx != 51) {
            printf("1-byte wrapped lwrb_find failed (idx=%lu)\r\n", (unsigned long)idx);
            retval = -1;
        }
        if (lwrb_find(&srb, "WXYQ!", 5, 0, &idx) != 0 || idx != 0) {
            printf("Wrap-spanning mismatch lwrb_find failed (idx=%lu)\r\n", (unsigned long)idx);
            retval = -1;
        }
        if (lwrb_find(&srb, "WXZ", 3, 0, &idx) != 0 || idx != 0) {
            printf("Middle-byte mismatch lwrb_find failed (idx=%lu)\r\n", (unsigned long)idx);
            retval = -1;
        }
    }

    printf("Peek test\r\n");
    {
        uint8_t peek_buff[8];
        size_t peek_len;
#define PEEK_TEST(_cond_)                                                                                              \
    do {                                                                                                               \
        if (!(_cond_)) {                                                                                               \
            printf("Test failed on line %u\r\n", (unsigned)__LINE__);                                                  \
            retval = -1;                                                                                               \
        }                                                                                                              \
    } while (0)

        /* Prepare buffer and write data */
        lwrb_reset(&buff);
        lwrb_write(&buff, "ABCDEFGH", 8);

        peek_len = lwrb_peek(&buff, 0, peek_buff, 8);
        PEEK_TEST(peek_len == 8);
        PEEK_TEST(memcmp(peek_buff, "ABCDEFGH", 8) == 0);

        /* Invalid data */
        peek_len = lwrb_peek(&buff, 0, peek_buff, 0);
        PEEK_TEST(peek_len == 0); /* Should return 0 */
        peek_len = lwrb_peek(NULL, 0, peek_buff, 3);
        PEEK_TEST(peek_len == 0); /* Should return 0 */
        peek_len = lwrb_peek(&buff, 0, NULL, 3);
        PEEK_TEST(peek_len == 0); /* Should return 0 */

        peek_len = lwrb_peek(&buff, 3, peek_buff, 5);
        PEEK_TEST(peek_len == 5);
        PEEK_TEST(memcmp(peek_buff, "DEFGH", 5) == 0);

        /* Peek with offset equal to buffer size */
        peek_len = lwrb_peek(&buff, 8, peek_buff, 5);
        PEEK_TEST(peek_len == 0);
        /* Peek with offset lower than the buffer size but size to read reaching total above the size */
        peek_len = lwrb_peek(&buff, 5, peek_buff, 5);
        PEEK_TEST(peek_len == 3); /* 3 bytes were read */
        PEEK_TEST(memcmp(peek_buff, "FGH", 3) == 0);

        /* Move read pointer and peek again */
        lwrb_read(&buff, tmp, 5); /* Read 5 bytes, 3 are left remaining */

        /* Try to read 8, but 3 is left inside */
        peek_len = lwrb_peek(&buff, 0, peek_buff, 8);
        PEEK_TEST(peek_len == 3);
        PEEK_TEST(memcmp(peek_buff, "FGH", 3) == 0);

        /* Try with offset to read 6, but 1 can be read then only */
        peek_len = lwrb_peek(&buff, 2, peek_buff, 6);
        PEEK_TEST(peek_len == 1);
        PEEK_TEST(memcmp(peek_buff, "H", 1) == 0);

        /* Should return 0 */
        peek_len = lwrb_peek(&buff, 3, peek_buff, 6);
        PEEK_TEST(peek_len == 0);

#undef PEEK_TEST
    }

    printf("Fast byte read/write test\r\n");
    {
        uint8_t val, byte_buff_data[4];
        lwrb_t byte_buff;
        size_t i;

#define BYTE_TEST(_exp_)                                                                                               \
    do {                                                                                                               \
        if (!(_exp_)) {                                                                                                \
            printf("Test failed on line %u\r\n", (unsigned)__LINE__);                                                  \
            retval = -1;                                                                                               \
        }                                                                                                              \
    } while (0)

        /* Buffer can hold 3 bytes */
        lwrb_init(&byte_buff, byte_buff_data, sizeof(byte_buff_data));

        /* Empty buffer, read must fail and keep output untouched */
        val = 0xA5;
        BYTE_TEST(lwrb_read_byte(&byte_buff, &val) == 0);
        BYTE_TEST(val == 0xA5);

        /* Fill to the full, then next write must fail */
        BYTE_TEST(lwrb_write_byte(&byte_buff, 'a') == 1);
        BYTE_TEST(lwrb_write_byte(&byte_buff, 'b') == 1);
        BYTE_TEST(lwrb_write_byte(&byte_buff, 'c') == 1);
        BYTE_TEST(lwrb_write_byte(&byte_buff, 'd') == 0);
        BYTE_TEST(lwrb_get_full(&byte_buff) == 3);
        BYTE_TEST(lwrb_get_free(&byte_buff) == 0);

        /* Read back in order */
        BYTE_TEST(lwrb_read_byte(&byte_buff, &val) == 1 && val == 'a');
        BYTE_TEST(lwrb_read_byte(&byte_buff, &val) == 1 && val == 'b');

        /* Wrap write pointer over the end of buffer */
        BYTE_TEST(lwrb_write_byte(&byte_buff, 'e') == 1);
        BYTE_TEST(lwrb_write_byte(&byte_buff, 'f') == 1);
        BYTE_TEST(byte_buff.w_ptr == 1);
        BYTE_TEST(lwrb_write_byte(&byte_buff, 'g') == 0);

        /* Wrap read pointer over the end of buffer */
        BYTE_TEST(lwrb_read_byte(&byte_buff, &val) == 1 && val == 'c');
        BYTE_TEST(lwrb_read_byte(&byte_buff, &val) == 1 && val == 'e');
        BYTE_TEST(lwrb_read_byte(&byte_buff, &val) == 1 && val == 'f');
        BYTE_TEST(byte_buff.r_ptr == 1);
        BYTE_TEST(lwrb_read_byte(&byte_buff, &val) == 0);

        /* Interoperability with regular API, over multiple wrap-arounds */
        for (i = 0; i < 10; ++i) {
            BYTE_TEST(lwrb_write(&byte_buff, "xy", 2) == 2);
            BYTE_TEST(lwrb_read_byte(&byte_buff, &val) == 1 && val == 'x');
            BYTE_TEST(lwrb_write_byte(&byte_buff, 'z') == 1);
            BYTE_TEST(lwrb_read(&byte_buff, tmp, 3) == 2 && memcmp(tmp, "yz", 2) == 0);
        }

        /* Buffer of size 1 can never hold data */
        lwrb_init(&byte_buff, byte_buff_data, 1);
        BYTE_TEST(lwrb_write_byte(&byte_buff, 'a') == 0);
        BYTE_TEST(lwrb_read_byte(&byte_buff, &val) == 0);

#undef BYTE_TEST
    }

    printf("Done!\r\n");
    return retval;
}
