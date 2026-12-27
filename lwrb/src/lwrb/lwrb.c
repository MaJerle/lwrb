/**
 * \file            lwrb.c
 * \brief           Lightweight ring buffer
 */

/*
 * Copyright (c) 2026 Tilen MAJERLE
 *
 * Permission is hereby granted, free of charge, to any person
 * obtaining a copy of this software and associated documentation
 * files (the "Software"), to deal in the Software without restriction,
 * including without limitation the rights to use, copy, modify, merge,
 * publish, distribute, sublicense, and/or sell copies of the Software,
 * and to permit persons to whom the Software is furnished to do so,
 * subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be
 * included in all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND,
 * EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES
 * OF MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE
 * AND NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT
 * HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY,
 * WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
 * FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR
 * OTHER DEALINGS IN THE SOFTWARE.
 *
 * This file is part of LwRB - Lightweight ring buffer library.
 *
 * Author:          Tilen MAJERLE <tilen@majerle.eu>
 * Version:         v3.4.1
 */
#include "lwrb/lwrb.h"

/* Memory set, copy and search functions */
#define BUF_MEMSET          memset
#define BUF_MEMCPY          memcpy
#define BUF_MEMCHR          memchr

/**
 * \brief           Minimum number of start positions left to check, for lwrb_find to use memchr.
 *                  With fewer positions left, function call overhead is assumed to cost more than advancing one by one.
 *
 * This is a heuristic value. It only affects speed, never the search result.
 */
#define BUF_FIND_MEMCHR_MIN 16

#define BUF_IS_VALID(b)     ((b) != NULL && (b)->buff != NULL && (b)->size > 0)
#define BUF_MIN(x, y)       ((x) < (y) ? (x) : (y))
#define BUF_MAX(x, y)       ((x) > (y) ? (x) : (y))
#define BUF_SEND_EVT(b, type, bp)                                                                                      \
    do {                                                                                                               \
        if ((b)->evt_fn != NULL) {                                                                                     \
            (b)->evt_fn((void*)(b), (type), (bp));                                                                     \
        }                                                                                                              \
    } while (0)

/*
 * Optional atomic operations.
 *
 * Disabling this does not just make individual reads/writes non-atomic,
 * it removes any ordering/visibility guarantee between the write and read
 * side entirely. Nothing in this file synchronizes threads or interrupts
 * anymore at that point - it becomes fully the application's job to add
 * whatever barriers, volatile access or locking the target platform needs.
 *
 * WARNING: With atomics disabled, r_ptr and w_ptr are plain (not even volatile)
 * variables. The compiler is free to reorder the data memcpy after the pointer
 * store, or to cache pointer values in registers. The read context can then
 * see the new w_ptr before the data is in memory (and vice versa for r_ptr).
 */
#ifdef LWRB_DISABLE_ATOMIC
#define LWRB_INIT(var, val)        (var) = (val)
#define LWRB_LOAD(var, type)       (var)
#define LWRB_STORE(var, val, type) (var) = (val)
#else
#define LWRB_INIT(var, val)        atomic_init(&(var), (val))
#define LWRB_LOAD(var, type)       atomic_load_explicit(&(var), (type))
#define LWRB_STORE(var, val, type) atomic_store_explicit(&(var), (val), (type))
#endif

/**
 * \brief           Initialize buffer handle to default values with size and buffer data array
 * \param[in]       buff: Ring buffer instance
 * \param[in]       buffdata: Pointer to memory to use as buffer data
 * \param[in]       size: Size of `buffdata` in units of bytes
 *                      Maximum number of bytes buffer can hold is `size - 1`
 * \note            Thread safety: not thread safe. Call once, before the buffer
 *                      is used from any thread/interrupt
 * \return          `1` on success, `0` otherwise
 */
uint8_t
lwrb_init(lwrb_t* buff, void* buffdata, lwrb_sz_t size) {
    if (buff == NULL || buffdata == NULL || size == 0) {
        return 0;
    }

    BUF_MEMSET(buff, 0, sizeof(*buff));
    buff->size = size;
    buff->buff = buffdata;
    LWRB_INIT(buff->w_ptr, 0);
    LWRB_INIT(buff->r_ptr, 0);
    return 1;
}

/**
 * \brief           Check if buff is initialized and ready to use
 * \note            Thread safety: any context. Reads buffer configuration only
 * \param[in]       buff: Ring buffer instance
 * \return          `1` if ready, `0` otherwise
 */
uint8_t
lwrb_is_ready(lwrb_t* buff) {
    return BUF_IS_VALID(buff);
}

/**
 * \brief           Free buffer memory
 * \note            Since implementation does not use dynamic allocation,
 *                  it just sets buffer handle to `NULL`
 * \note            Thread safety: not thread safe. Application must ensure
 *                      the buffer is no longer used from any thread/interrupt
 * \param[in]       buff: Ring buffer instance
 */
void
lwrb_free(lwrb_t* buff) {
    if (BUF_IS_VALID(buff)) {
        buff->buff = NULL;
    }
}

/**
 * \brief           Set event function callback for different buffer operations
 * \note            Thread safety: not thread safe, and not meant to be. Set it once during setup,
 *                      right after \ref lwrb_init, before the buffer is touched from
 *                      more than one thread/interrupt.
 * \note            Callback is called from the context of the function that triggered the event:
 *                      \ref LWRB_EVT_WRITE from write context, \ref LWRB_EVT_READ from read context.
 *                      Both can run at the same time, callback implementation must be safe for that
 * \param[in]       buff: Ring buffer instance
 * \param[in]       evt_fn: Callback function
 */
void
lwrb_set_evt_fn(lwrb_t* buff, lwrb_evt_fn evt_fn) {
    if (BUF_IS_VALID(buff)) {
        buff->evt_fn = evt_fn;
    }
}

/**
 * \brief           Set custom buffer argument, that can be retrieved in the event function
 * \note            Thread safety: not thread safe, and not meant to be. Set it once during setup,
 *                      right after \ref lwrb_init, before the buffer is touched from
 *                      more than one thread/interrupt.
 * \param[in]       buff: Ring buffer instance
 * \param[in]       arg: Custom user argument
 */
void
lwrb_set_arg(lwrb_t* buff, void* arg) {
    if (BUF_IS_VALID(buff)) {
        buff->arg = arg;
    }
}

/**
 * \brief           Get custom buffer argument, previously set with \ref lwrb_set_arg
 * \note            Thread safety: any context. Reads buffer configuration only
 * \param[in]       buff: Ring buffer instance
 * \return          User argument, previously set with \ref lwrb_set_arg
 */
void*
lwrb_get_arg(lwrb_t* buff) {
    return buff != NULL ? buff->arg : NULL;
}

/**
 * \brief           Write data to buffer.
 *                  Copies data from `data` array to buffer and advances the write pointer for a maximum of `btw` number
 * of bytes.
 *
 *                  It copies less if there is less memory available in the buffer.
 *                  User must check the return value of the function and compare it to
 *                  the requested write length, to determine if everything has been written
 *
 * \note            Use \ref lwrb_write_ex for more advanced usage
 * \note            Thread safety: write context. Safe to call concurrently with read context functions,
 *                      as long as all write context calls come from one thread or one interrupt
 *
 * \param[in]       buff: Ring buffer instance
 * \param[in]       data: Pointer to data to write into buffer
 * \param[in]       btw: Number of bytes to write
 * \return          Number of bytes written to buffer.
 *                      When returned value is less than `btw`, there was no enough memory available
 *                      to copy full data array.
 */
lwrb_sz_t
lwrb_write(lwrb_t* buff, const void* data, lwrb_sz_t btw) {
    lwrb_sz_t written = 0;

    if (lwrb_write_ex(buff, data, btw, &written, 0)) {
        return written;
    }
    return 0;
}

/**
 * \brief           Write extended functionality
 * \note            Thread safety: write context. Safe to call concurrently with read context functions,
 *                      as long as all write context calls come from one thread or one interrupt
 *
 * \param           buff: Ring buffer instance
 * \param           data: Pointer to data to write into buffer
 * \param           btw: Number of bytes to write
 * \param           bwritten: Output pointer to write number of bytes written into the buffer.
 *                      Set to `0` when function returns `0`. Can be set to `NULL`
 * \param           flags: Optional flags.
 *                      \ref LWRB_FLAG_WRITE_ALL: Request to write all data (up to btw).
 *                          Will early return if no memory available
 * \return          `1` if write operation OK, `0` otherwise
 */
uint8_t
lwrb_write_ex(lwrb_t* buff, const void* data, lwrb_sz_t btw, lwrb_sz_t* bwritten, uint16_t flags) {
    lwrb_sz_t tocopy = 0, free_len = 0, w_ptr = 0;
    const uint8_t* d_ptr = data;

    if (bwritten != NULL) {
        *bwritten = 0;
    }
    if (!BUF_IS_VALID(buff) || data == NULL || btw == 0) {
        return 0;
    }

    /* Calculate maximum number of bytes available to write */
    free_len = lwrb_get_free(buff);
    /* If no memory, or if user wants to write ALL data but no enough space, exit early */
    if (free_len == 0 || (free_len < btw && (flags & LWRB_FLAG_WRITE_ALL))) {
        return 0;
    }
    btw = BUF_MIN(free_len, btw);
    w_ptr = LWRB_LOAD(buff->w_ptr, memory_order_acquire);

    /* Step 1: Write data to linear part of buffer */
    tocopy = BUF_MIN(buff->size - w_ptr, btw);
    BUF_MEMCPY(&buff->buff[w_ptr], d_ptr, tocopy);
    d_ptr += tocopy;
    w_ptr += tocopy;
    btw -= tocopy;

    /* Step 2: Write data to beginning of buffer (overflow part) */
    if (btw > 0) {
        BUF_MEMCPY(buff->buff, d_ptr, btw);
        w_ptr = btw;
    }

    /* Step 3: Check end of buffer */
    if (w_ptr >= buff->size) {
        w_ptr = 0;
    }

    /*
     * Write final value to the actual running variable.
     * This is to ensure no read operation can access intermediate data
     */
    LWRB_STORE(buff->w_ptr, w_ptr, memory_order_release);

    BUF_SEND_EVT(buff, LWRB_EVT_WRITE, tocopy + btw);
    if (bwritten != NULL) {
        *bwritten = tocopy + btw;
    }
    return 1;
}

/**
 * \brief           Read data from buffer.
 *                  Copies data from buffer to `data` array and advances the read pointer for a maximum of `btr` number
 * of bytes.
 *
 *                  It copies less if there is less data available in the buffer.
 *
 * \note            Use \ref lwrb_read_ex for more advanced usage
 * \note            Thread safety: read context. Safe to call concurrently with write context functions,
 *                      as long as all read context calls come from one thread or one interrupt
 *
 * \param[in]       buff: Ring buffer instance
 * \param[out]      data: Pointer to output memory to copy buffer data to
 * \param[in]       btr: Number of bytes to read
 * \return          Number of bytes read and copied to data array
 */
lwrb_sz_t
lwrb_read(lwrb_t* buff, void* data, lwrb_sz_t btr) {
    lwrb_sz_t read = 0;

    if (lwrb_read_ex(buff, data, btr, &read, 0)) {
        return read;
    }
    return 0;
}

/**
 * \brief           Read extended functionality
 * \note            Thread safety: read context. Safe to call concurrently with write context functions,
 *                      as long as all read context calls come from one thread or one interrupt
 *
 * \param           buff: Ring buffer instance
 * \param           data: Pointer to memory to write read data from buffer
 * \param           btr: Number of bytes to read
 * \param           bread: Output pointer to write number of bytes read from buffer and written to the
 *                      output `data` variable. Set to `0` when function returns `0`. Can be set to `NULL`
 * \param           flags: Optional flags
 *                      \ref LWRB_FLAG_READ_ALL: Request to read all data (up to btr).
 *                          Will early return if no enough bytes in the buffer
 * \return          `1` if read operation OK, `0` otherwise
 */
uint8_t
lwrb_read_ex(lwrb_t* buff, void* data, lwrb_sz_t btr, lwrb_sz_t* bread, uint16_t flags) {
    lwrb_sz_t tocopy = 0, full = 0, r_ptr = 0;
    uint8_t* d_ptr = data;

    if (bread != NULL) {
        *bread = 0;
    }
    if (!BUF_IS_VALID(buff) || data == NULL || btr == 0) {
        return 0;
    }

    /* Calculate maximum number of bytes available to read */
    full = lwrb_get_full(buff);
    if (full == 0 || (full < btr && (flags & LWRB_FLAG_READ_ALL))) {
        return 0;
    }
    btr = BUF_MIN(full, btr);
    r_ptr = LWRB_LOAD(buff->r_ptr, memory_order_acquire);

    /* Step 1: Read data from linear part of buffer */
    tocopy = BUF_MIN(buff->size - r_ptr, btr);
    BUF_MEMCPY(d_ptr, &buff->buff[r_ptr], tocopy);
    d_ptr += tocopy;
    r_ptr += tocopy;
    btr -= tocopy;

    /* Step 2: Read data from beginning of buffer (overflow part) */
    if (btr > 0) {
        BUF_MEMCPY(d_ptr, buff->buff, btr);
        r_ptr = btr;
    }

    /* Step 3: Check end of buffer */
    if (r_ptr >= buff->size) {
        r_ptr = 0;
    }

    /*
     * Write final value to the actual running variable.
     * This is to ensure no write operation can access intermediate data
     */
    LWRB_STORE(buff->r_ptr, r_ptr, memory_order_release);

    BUF_SEND_EVT(buff, LWRB_EVT_READ, tocopy + btr);
    if (bread != NULL) {
        *bread = tocopy + btr;
    }
    return 1;
}

/**
 * \brief           Write single byte to buffer, optimized for speed
 *
 *                  Lightweight alternative to `lwrb_write(buff, &val, 1)`, without memory copy,
 *                  free length calculation or any parameter validation.
 *
 * \note            No parameter checks are performed. Caller must guarantee that
 *                      `buff` is not `NULL` and buffer has been successfully initialized
 *                      with \ref lwrb_init (and not freed with \ref lwrb_free)
 * \note            Thread safety: write context. Safe to call concurrently with read context functions,
 *                      as long as all write context calls come from one thread or one interrupt
 *
 * \param[in]       buff: Ring buffer instance. Must be valid and initialized
 * \param[in]       val: Byte to write
 * \return          `1` if byte has been written, `0` if buffer is full
 */
uint8_t
lwrb_write_byte(lwrb_t* buff, uint8_t val) {
    lwrb_sz_t w_ptr = 0, w_next = 0;

    /* Write pointer is owned by the write context, relaxed load is enough */
    w_ptr = LWRB_LOAD(buff->w_ptr, memory_order_relaxed);
    w_next = w_ptr + 1;
    if (w_next >= buff->size) {
        w_next = 0;
    }

    /* Buffer is full when next write position reaches read pointer */
    if (w_next == LWRB_LOAD(buff->r_ptr, memory_order_acquire)) {
        return 0;
    }
    buff->buff[w_ptr] = val;

    /* Publish data to the read context */
    LWRB_STORE(buff->w_ptr, w_next, memory_order_release);

    BUF_SEND_EVT(buff, LWRB_EVT_WRITE, 1);
    return 1;
}

/**
 * \brief           Read single byte from buffer, optimized for speed
 *
 *                  Lightweight alternative to `lwrb_read(buff, val, 1)`, without memory copy,
 *                  full length calculation or any parameter validation.
 *
 * \note            No parameter checks are performed. Caller must guarantee that
 *                      `buff` is not `NULL` and buffer has been successfully initialized
 *                      with \ref lwrb_init (and not freed with \ref lwrb_free), and that `val` is not `NULL`
 * \note            Thread safety: read context. Safe to call concurrently with write context functions,
 *                      as long as all read context calls come from one thread or one interrupt
 *
 * \param[in]       buff: Ring buffer instance. Must be valid and initialized
 * \param[out]      val: Pointer to output byte. Must not be `NULL`. Unchanged when function returns `0`
 * \return          `1` if byte has been read, `0` if buffer is empty
 */
uint8_t
lwrb_read_byte(lwrb_t* buff, uint8_t* val) {
    lwrb_sz_t r_ptr = 0;

    /* Read pointer is owned by the read context, relaxed load is enough */
    r_ptr = LWRB_LOAD(buff->r_ptr, memory_order_relaxed);

    /* Buffer is empty when both pointers are equal */
    if (r_ptr == LWRB_LOAD(buff->w_ptr, memory_order_acquire)) {
        return 0;
    }
    *val = buff->buff[r_ptr];
    if (++r_ptr >= buff->size) {
        r_ptr = 0;
    }

    /* Release memory to the write context */
    LWRB_STORE(buff->r_ptr, r_ptr, memory_order_release);

    BUF_SEND_EVT(buff, LWRB_EVT_READ, 1);
    return 1;
}

/**
 * \brief           Read from buffer without changing read pointer (peek only)
 * \note            Thread safety: read context. Safe to call concurrently with write context functions,
 *                      as long as all read context calls come from one thread or one interrupt
 *                      Data is not consumed, but the read pointer must not move during the call,
 *                      hence it must be called from the same thread/interrupt as \ref lwrb_read
 * \param[in]       buff: Ring buffer instance
 * \param[in]       skip_count: Number of bytes to skip before reading data
 * \param[out]      data: Pointer to output memory to copy buffer data to
 * \param[in]       btp: Number of bytes to peek
 * \return          Number of bytes peeked and written to output array
 */
lwrb_sz_t
lwrb_peek(const lwrb_t* buff, lwrb_sz_t skip_count, void* data, lwrb_sz_t btp) {
    lwrb_sz_t full = 0, tocopy = 0, r_ptr = 0;
    uint8_t* d_ptr = data;

    if (!BUF_IS_VALID(buff) || data == NULL || btp == 0) {
        return 0;
    }

    /*
     * Calculate maximum number of bytes available to read
     * and check if we can even fit to it.
     *
     * The skip count at size of buffer or above is invalid input,
     * thus we can safely exit the function call
     */
    full = lwrb_get_full(buff);
    if (skip_count >= full) {
        return 0;
    }
    r_ptr = LWRB_LOAD(buff->r_ptr, memory_order_relaxed);
    r_ptr += skip_count;
    full -= skip_count;
    if (r_ptr >= buff->size) {
        r_ptr -= buff->size;
    }
    btp = BUF_MIN(full, btp);

    /* Step 1: Read data from linear part of the buffer */
    tocopy = BUF_MIN(buff->size - r_ptr, btp);
    BUF_MEMCPY(d_ptr, &buff->buff[r_ptr], tocopy);
    d_ptr += tocopy;
    btp -= tocopy;

    /* Step 2: Read data from the beginning of the buffer (overflow part) */
    if (btp > 0) {
        BUF_MEMCPY(d_ptr, buff->buff, btp);
    }
    return tocopy + btp;
}

/**
 * \brief           Get available size in buffer for write operation
 * \note            Thread safety: any context, returns a snapshot.
 *                      Value is a guaranteed minimum only when called from the write context.
 *                      From read context the value may already be smaller when returned
 * \param[in]       buff: Ring buffer instance
 * \return          Number of free bytes in memory
 */
lwrb_sz_t
lwrb_get_free(const lwrb_t* buff) {
    lwrb_sz_t size = 0, w_ptr = 0, r_ptr = 0;

    if (!BUF_IS_VALID(buff)) {
        return 0;
    }

    /*
     * Copy buffer pointers to local variables with atomic access.
     *
     * To ensure thread safety (only when in single-entry, single-exit FIFO mode use case),
     * it is important to write buffer r and w values to local w and r variables.
     *
     * Local variables will ensure below if statements will always use the same value,
     * even if buff->w or buff->r get changed during interrupt processing.
     *
     * They may change during load operation, important is that
     * they do not change during if-else operations following these assignments.
     *
     * lwrb_get_free is only called for write purpose, and when in FIFO mode, then:
     * - buff->w pointer will not change by another process/interrupt because we are in write mode just now
     * - buff->r pointer may change by another process. If it gets changed after buff->r has been loaded to local
     * variable, buffer will see "free size" less than it actually is. This is not a problem, application can always try
     * again to write more data to remaining free memory that was read just during copy operation
     */
    w_ptr = LWRB_LOAD(buff->w_ptr, memory_order_relaxed);
    r_ptr = LWRB_LOAD(buff->r_ptr, memory_order_acquire);

    if (w_ptr >= r_ptr) {
        size = buff->size - (w_ptr - r_ptr);
    } else {
        size = r_ptr - w_ptr;
    }

    /* Buffer free size is always 1 less than actual size */
    return size - 1;
}

/**
 * \brief           Get number of bytes currently available in buffer
 * \note            Thread safety: any context, returns a snapshot.
 *                      Value is a guaranteed minimum only when called from the read context.
 *                      From write context the value may already be smaller when returned
 * \param[in]       buff: Ring buffer instance
 * \return          Number of bytes ready to be read
 */
lwrb_sz_t
lwrb_get_full(const lwrb_t* buff) {
    lwrb_sz_t size = 0, w_ptr = 0, r_ptr = 0;

    if (!BUF_IS_VALID(buff)) {
        return 0;
    }

    /*
     * Copy buffer pointers to local variables.
     *
     * To ensure thread safety (only when in single-entry, single-exit FIFO mode use case),
     * it is important to write buffer r and w values to local w and r variables.
     *
     * Local variables will ensure below if statements will always use the same value,
     * even if buff->w or buff->r get changed during interrupt processing.
     *
     * They may change during load operation, important is that
     * they do not change during if-else operations following these assignments.
     *
     * lwrb_get_full is only called for read purpose, and when in FIFO mode, then:
     * - buff->r pointer will not change by another process/interrupt because we are in read mode just now
     * - buff->w pointer may change by another process. If it gets changed after buff->w has been loaded to local
     * variable, buffer will see "full size" less than it really is. This is not a problem, application can always try
     * again to read more data from remaining full memory that was written just during copy operation
     */
    w_ptr = LWRB_LOAD(buff->w_ptr, memory_order_acquire);
    r_ptr = LWRB_LOAD(buff->r_ptr, memory_order_relaxed);

    if (w_ptr >= r_ptr) {
        size = w_ptr - r_ptr;
    } else {
        size = buff->size - (r_ptr - w_ptr);
    }
    return size;
}

/**
 * \brief           Resets buffer to default values. Buffer size is not modified
 * \note            Thread safety: not thread safe. Modifies read and write pointers in two separate stores.
 *                      When used, application must ensure there is no active read/write operation
 * \param[in]       buff: Ring buffer instance
 */
void
lwrb_reset(lwrb_t* buff) {
    if (BUF_IS_VALID(buff)) {
        LWRB_STORE(buff->w_ptr, 0, memory_order_release);
        LWRB_STORE(buff->r_ptr, 0, memory_order_release);
        BUF_SEND_EVT(buff, LWRB_EVT_RESET, 0);
    }
}

/**
 * \brief           Get linear address for buffer for fast read
 * \note            Thread safety: read context. Safe to call concurrently with write context functions,
 *                      as long as all read context calls come from one thread or one interrupt
 * \param[in]       buff: Ring buffer instance
 * \return          Linear buffer start address
 */
void*
lwrb_get_linear_block_read_address(const lwrb_t* buff) {
    lwrb_sz_t ptr = 0;

    if (!BUF_IS_VALID(buff)) {
        return NULL;
    }
    ptr = LWRB_LOAD(buff->r_ptr, memory_order_relaxed);
    return &buff->buff[ptr];
}

/**
 * \brief           Get length of linear block address before it overflows for read operation
 * \note            Thread safety: read context. Safe to call concurrently with write context functions,
 *                      as long as all read context calls come from one thread or one interrupt
 * \param[in]       buff: Ring buffer instance
 * \return          Linear buffer size in units of bytes for read operation
 */
lwrb_sz_t
lwrb_get_linear_block_read_length(const lwrb_t* buff) {
    lwrb_sz_t len = 0, w_ptr = 0, r_ptr = 0;

    if (!BUF_IS_VALID(buff)) {
        return 0;
    }

    /*
     * Use temporary values in case they are changed during operations.
     * See lwrb_get_free or lwrb_get_full functions for more information why this is OK.
     */
    w_ptr = LWRB_LOAD(buff->w_ptr, memory_order_acquire);
    r_ptr = LWRB_LOAD(buff->r_ptr, memory_order_relaxed);

    if (w_ptr > r_ptr) {
        len = w_ptr - r_ptr;
    } else if (r_ptr > w_ptr) {
        len = buff->size - r_ptr;
    } else {
        len = 0;
    }
    return len;
}

/**
 * \brief           Skip (ignore; advance read pointer) buffer data
 * Marks data as read in the buffer and increases free memory for up to `len` bytes
 *
 * \note            Useful at the end of streaming transfer such as DMA
 * \note            Thread safety: read context. Safe to call concurrently with write context functions,
 *                      as long as all read context calls come from one thread or one interrupt
 * \param[in]       buff: Ring buffer instance
 * \param[in]       len: Number of bytes to skip and mark as read
 * \return          Number of bytes skipped
 */
lwrb_sz_t
lwrb_skip(lwrb_t* buff, lwrb_sz_t len) {
    lwrb_sz_t full = 0, r_ptr = 0;

    if (!BUF_IS_VALID(buff) || len == 0) {
        return 0;
    }

    full = lwrb_get_full(buff);
    len = BUF_MIN(len, full);
    if (len == 0) {
        return 0;
    }
    r_ptr = LWRB_LOAD(buff->r_ptr, memory_order_acquire);
    r_ptr += len;
    if (r_ptr >= buff->size) {
        r_ptr -= buff->size;
    }
    LWRB_STORE(buff->r_ptr, r_ptr, memory_order_release);
    BUF_SEND_EVT(buff, LWRB_EVT_READ, len);
    return len;
}

/**
 * \brief           Get linear address for buffer for fast write
 * \note            Thread safety: write context. Safe to call concurrently with read context functions,
 *                      as long as all write context calls come from one thread or one interrupt
 * \param[in]       buff: Ring buffer instance
 * \return          Linear buffer start address
 */
void*
lwrb_get_linear_block_write_address(const lwrb_t* buff) {
    lwrb_sz_t ptr = 0;

    if (!BUF_IS_VALID(buff)) {
        return NULL;
    }
    ptr = LWRB_LOAD(buff->w_ptr, memory_order_relaxed);
    return &buff->buff[ptr];
}

/**
 * \brief           Get length of linear block address before it overflows for write operation
 * \note            Thread safety: write context. Safe to call concurrently with read context functions,
 *                      as long as all write context calls come from one thread or one interrupt
 * \param[in]       buff: Ring buffer instance
 * \return          Linear buffer size in units of bytes for write operation
 */
lwrb_sz_t
lwrb_get_linear_block_write_length(const lwrb_t* buff) {
    lwrb_sz_t len = 0, w_ptr = 0, r_ptr = 0;

    if (!BUF_IS_VALID(buff)) {
        return 0;
    }

    /*
     * Use temporary values in case they are changed during operations.
     * See lwrb_get_free or lwrb_get_full functions for more information why this is OK.
     */
    w_ptr = LWRB_LOAD(buff->w_ptr, memory_order_relaxed);
    r_ptr = LWRB_LOAD(buff->r_ptr, memory_order_acquire);

    if (w_ptr >= r_ptr) {
        len = buff->size - w_ptr;
        /*
         * When read pointer is 0,
         * maximal length is one less as if too many bytes
         * are written, buffer would be considered empty again (r == w)
         */
        if (r_ptr == 0) {
            /*
             * Cannot overflow:
             * - If r is not 0, statement does not get called
             * - buff->size cannot be 0 and if r is 0, len is greater 0
             */
            --len;
        }
    } else {
        len = r_ptr - w_ptr - 1;
    }
    return len;
}

/**
 * \brief           Advance write pointer in the buffer.
 * Similar to skip function but modifies write pointer instead of read
 *
 * \note            Useful when hardware is writing to buffer and application needs to increase number
 *                      of bytes written to buffer by hardware
 * \note            Thread safety: write context. Safe to call concurrently with read context functions,
 *                      as long as all write context calls come from one thread or one interrupt
 * \param[in]       buff: Ring buffer instance
 * \param[in]       len: Number of bytes to advance
 * \return          Number of bytes advanced for write operation
 */
lwrb_sz_t
lwrb_advance(lwrb_t* buff, lwrb_sz_t len) {
    lwrb_sz_t free_len = 0, w_ptr = 0;

    if (!BUF_IS_VALID(buff) || len == 0) {
        return 0;
    }

    /* Use local variables before writing back to main structure */
    free_len = lwrb_get_free(buff);
    len = BUF_MIN(len, free_len);
    if (len == 0) {
        return 0;
    }
    w_ptr = LWRB_LOAD(buff->w_ptr, memory_order_acquire);
    w_ptr += len;
    if (w_ptr >= buff->size) {
        w_ptr -= buff->size;
    }
    LWRB_STORE(buff->w_ptr, w_ptr, memory_order_release);
    BUF_SEND_EVT(buff, LWRB_EVT_WRITE, len);
    return len;
}

/**
 * \brief           Searches for a *needle* in an array, starting from given offset.
 *
 * \note            Thread safety: read context. Safe to call concurrently with write context functions,
 *                      as long as all read context calls come from one thread or one interrupt
 *                      Data is not consumed, but the read pointer must not move during the call,
 *                      hence it must be called from the same thread/interrupt as \ref lwrb_read
 *
 * \param           buff: Ring buffer to search for needle in
 * \param           bts: Constant byte array sequence to search for in a buffer
 * \param           len: Length of the \arg bts array
 * \param           start_offset: Start offset in the buffer to start the search from.
 *                          We skip any bytes before this offset.
 * \param           found_idx: Pointer to variable to write index in array where bts has been found.
 *                      Index is relative to the read pointer, not to \arg start_offset.
 *                      Must not be set to `NULL`
 * \return          `1` if \arg bts found, `0` otherwise
 */
uint8_t
lwrb_find(const lwrb_t* buff, const void* bts, lwrb_sz_t len, lwrb_sz_t start_offset, lwrb_sz_t* found_idx) {
    lwrb_sz_t full = 0, search_start_pos = 0, remaining = 0;
    const uint8_t* needle = bts;

    if (!BUF_IS_VALID(buff) || needle == NULL || len == 0 || found_idx == NULL) {
        return 0;
    }
    *found_idx = 0;

    /* Verify initial conditions */
    full = lwrb_get_full(buff);
    if (start_offset > full || len > (full - start_offset)) {
        return 0;
    }

    /* Get the current position and advance by the start offset, wrapping at the end of buffer memory.
        Start pos holds the array read position, not the index from read pointer */
    search_start_pos = LWRB_LOAD(buff->r_ptr, memory_order_relaxed);
    search_start_pos = (start_offset >= (buff->size - search_start_pos))
                           ? (start_offset - (buff->size - search_start_pos))
                           : (search_start_pos + start_offset);

    /* Number of start positions left to check, including the current one */
    remaining = full - start_offset - len + 1;

    /* Each iteration checks one start position. If there is no match, it decides how far to move the start */
    while (remaining > 0) {
        lwrb_sz_t r_ptr = search_start_pos, n_idx = 0, skip = 1;

        /* Simple byte by byte comparison, on failure, keep the indexes as they are, which are used later */
        while (buff->buff[r_ptr] == needle[n_idx]) {
            if (++n_idx == len) {
                *found_idx = start_offset;
                return 1;
            }
            if (++r_ptr == buff->size) {
                r_ptr = 0;
            }
        }

        /*
         * We did not find a match at this start position, comparison failed at needle[n_idx].
         * Any later match must also have the needle[n_idx] byte, n_idx bytes after its start.
         *
         * Try to find the next occurrence of needle[n_idx] in the buffer memory and if found,
         * move the start by the distance between the mismatch (r_ptr) and the new hit.
         *
         * We do the following:
         *
         * - Define max search length, so that we don't overshoot the remaining start positions or buffer memory.
         * - Use BUF_MEMCHR to find the next occurrence of the mismatched byte within the defined span.
         * - Calculate the skip distance based on the found position, or use the full span if not found.
         *      In that case, search continues after the wrap, or ends if no start positions are left.
         *
         * This block only runs when the remaining is greater than or equal to BUF_FIND_MEMCHR_MIN,
         * or else we skip it and we skip the search by only 1 position at a time.
         */
        if (remaining >= BUF_FIND_MEMCHR_MIN && (r_ptr + 1) < buff->size && buff->buff[r_ptr + 1] != needle[n_idx]) {
            lwrb_sz_t span = BUF_MIN(remaining, buff->size - r_ptr);
            const uint8_t* hit = BUF_MEMCHR(&buff->buff[r_ptr + 1], needle[n_idx], span - 1);
            skip = (hit != NULL) ? (lwrb_sz_t)(hit - &buff->buff[r_ptr]) : span;
        }

        /* Move to the next start position and wrap at the end of buffer memory */
        search_start_pos = (skip >= (buff->size - search_start_pos)) ? (skip - (buff->size - search_start_pos))
                                                                     : (search_start_pos + skip);
        start_offset += skip;
        remaining -= skip;
    }
    return 0;
}
