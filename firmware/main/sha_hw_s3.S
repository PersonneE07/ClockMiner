/*
 * Hardware SHA-256 mining loop for the ESP32-S3, in assembly.
 *
 * Same pipeline as hw_batch_pipe() in mining.c: the engine takes in its 16
 * message words when a block starts, so the next block is written while the
 * current one is computed. Loads and stores go in pairs so the LX7 core can
 * overlap them. Inspired by the AxeHub fork of NerdMiner (MIT licence).
 *
 *   uint32_t sha_hw_s3_mine(const sha_hw_ctx_t *ctx,   a2
 *                           const uint32_t *mid,        a3  midstate, 8 words
 *                           const uint32_t *blk,        a4  header words 16..18
 *                           uint32_t *nonce_io,         a5  first nonce in, next nonce out
 *                           uint32_t nonce_end,         a6
 *                           uint32_t *out_hash);        a7  8 words
 *
 * Returns 1 when the digest of nonce *nonce_io has its top 16 bits of word 7
 * at zero (digest in out_hash), 0 when the range is done (*nonce_io = end).
 * ctx holds: SHA base, TEXT base, H base, block-2 length word, second-hash
 * length word (kept out of literal pools).
 */

    .section .iram1.sha_hw_s3, "ax"
    .align 4
    .global sha_hw_s3_mine
    .type   sha_hw_s3_mine, @function

sha_hw_s3_mine:
    entry   a1, 32

    l32i.n  a8,  a2, 0              /* SHA registers base */
    l32i.n  a9,  a2, 4              /* TEXT (message words) */
    l32i.n  a10, a2, 8              /* H (state) */
    l32i.n  a14, a2, 12             /* word 15 of block 2: 640 bits */
    l32i.n  a15, a2, 16             /* word 15 of the second hash: 256 bits */
    movi.n  a2, 1                   /* trigger value */

    l32i.n  a11, a5, 0
    beq     a11, a6, .Ldone

    /* first block 2: midstate -> H, header tail + nonce + padding -> TEXT */
    l32i.n  a12, a3, 0
    l32i.n  a13, a3, 4
    s32i.n  a12, a10, 0
    s32i.n  a13, a10, 4
    l32i.n  a12, a3, 8
    l32i.n  a13, a3, 12
    s32i.n  a12, a10, 8
    s32i.n  a13, a10, 12
    l32i.n  a12, a3, 16
    l32i.n  a13, a3, 20
    s32i.n  a12, a10, 16
    s32i.n  a13, a10, 20
    l32i.n  a12, a3, 24
    l32i.n  a13, a3, 28
    s32i.n  a12, a10, 24
    s32i.n  a13, a10, 28

    l32i.n  a12, a4, 0
    l32i.n  a13, a4, 4
    s32i.n  a12, a9, 0
    s32i.n  a13, a9, 4
    l32i.n  a12, a4, 8
    s32i.n  a12, a9, 8
    s32i.n  a11, a9, 12
    movi.n  a12, 0x80
    s32i.n  a12, a9, 16
    movi.n  a12, 0
    s32i.n  a12, a9, 20
    s32i.n  a12, a9, 24
    s32i.n  a12, a9, 28
    s32i.n  a12, a9, 32
    s32i.n  a12, a9, 36
    s32i.n  a12, a9, 40
    s32i.n  a12, a9, 44
    s32i.n  a12, a9, 48
    s32i.n  a12, a9, 52
    s32i.n  a12, a9, 56
    s32i.n  a14, a9, 60

    movi.n  a12, 2
    s32i.n  a12, a8, 0              /* SHA_MODE = SHA-256 */
    s32i.n  a2,  a8, 20             /* SHA_CONTINUE */

.Lloop:
    /* while block 2 runs: padding of the second hash */
    movi.n  a12, 0x80
    s32i.n  a12, a9, 32
    s32i.n  a15, a9, 60

.Lwait1:
    l32i.n  a12, a8, 24             /* SHA_BUSY */
    bnez.n  a12, .Lwait1

    /* first hash -> message of the second hash */
    l32i.n  a12, a10, 0
    l32i.n  a13, a10, 4
    s32i.n  a12, a9, 0
    s32i.n  a13, a9, 4
    l32i.n  a12, a10, 8
    l32i.n  a13, a10, 12
    s32i.n  a12, a9, 8
    s32i.n  a13, a9, 12
    l32i.n  a12, a10, 16
    l32i.n  a13, a10, 20
    s32i.n  a12, a9, 16
    s32i.n  a13, a9, 20
    l32i.n  a12, a10, 24
    l32i.n  a13, a10, 28
    s32i.n  a12, a9, 24
    s32i.n  a13, a9, 28

    s32i.n  a2,  a8, 16             /* SHA_START */

    /* while the second hash runs: block 2 of the next nonce */
    addi.n  a11, a11, 1
    l32i.n  a12, a4, 0
    l32i.n  a13, a4, 4
    s32i.n  a12, a9, 0
    s32i.n  a13, a9, 4
    l32i.n  a12, a4, 8
    s32i.n  a12, a9, 8
    s32i.n  a11, a9, 12
    movi.n  a12, 0x80
    s32i.n  a12, a9, 16
    movi.n  a12, 0
    s32i.n  a12, a9, 20
    s32i.n  a12, a9, 24
    s32i.n  a12, a9, 28
    s32i.n  a12, a9, 32
    s32i.n  a14, a9, 60

.Lwait2:
    l32i.n  a12, a8, 24
    bnez.n  a12, .Lwait2

    /* filter: top 16 bits of word 7 at zero */
    l32i.n  a12, a10, 28
    extui   a13, a12, 16, 16
    beqz    a13, .Lcandidate

    beq     a11, a6, .Ldone

    /* midstate back into H for the next block 2 */
    l32i.n  a12, a3, 0
    l32i.n  a13, a3, 4
    s32i.n  a12, a10, 0
    s32i.n  a13, a10, 4
    l32i.n  a12, a3, 8
    l32i.n  a13, a3, 12
    s32i.n  a12, a10, 8
    s32i.n  a13, a10, 12
    l32i.n  a12, a3, 16
    l32i.n  a13, a3, 20
    s32i.n  a12, a10, 16
    s32i.n  a13, a10, 20
    l32i.n  a12, a3, 24
    l32i.n  a13, a3, 28
    s32i.n  a12, a10, 24
    s32i.n  a13, a10, 28

    s32i.n  a2,  a8, 20             /* SHA_CONTINUE */
    j       .Lloop

.Lcandidate:
    l32i.n  a12, a10, 0
    l32i.n  a13, a10, 4
    s32i.n  a12, a7, 0
    s32i.n  a13, a7, 4
    l32i.n  a12, a10, 8
    l32i.n  a13, a10, 12
    s32i.n  a12, a7, 8
    s32i.n  a13, a7, 12
    l32i.n  a12, a10, 16
    l32i.n  a13, a10, 20
    s32i.n  a12, a7, 16
    s32i.n  a13, a7, 20
    l32i.n  a12, a10, 24
    l32i.n  a13, a10, 28
    s32i.n  a12, a7, 24
    s32i.n  a13, a7, 28
    addi.n  a11, a11, -1            /* the nonce this digest belongs to */
    s32i.n  a11, a5, 0
    movi.n  a2, 1
    retw.n

.Ldone:
    s32i.n  a11, a5, 0
    movi.n  a2, 0
    retw.n

    .size sha_hw_s3_mine, . - sha_hw_s3_mine
