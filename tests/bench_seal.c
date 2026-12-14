/*
 * The cost of sealing on the host (docs/sec10-protocol.md section 10). Not a pass or fail test: it prints, and the number it makes is the
 * time of the portable C of the core (HMAC over mf_sha256) next to the whole block with OpenSSL's AES-GCM. The device's cycles are an estimate from
 * these, see the document. Run it by hand: build/bench_seal.
 */
#define _POSIX_C_SOURCE 200809L
#include <stdio.h>
#include <string.h>
#include <time.h>

#include "mf_hpke.h"
#include "mf_seal.h"
#include "tb_crypto.h"

static double now_ns(void)
{
    struct timespec ts;

    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec * 1e9 + ts.tv_nsec;
}

int main(void)
{
    enum { PACKETS = 40000, PKT = 80 };
    static tb_t t;
    mf_sec_t sec;
    mf_seal_t z;
    uint8_t srv[65], pkt[PKT], hdr[MF_SEAL_HEADER_MAX], key[32] = {1}, tmp[32], msg[560] = {2};
    uint8_t sk[32] = {7}, ssk[32] = {9};
    mf_key_t k;
    double t0, t1, t2;
    int blocks = 0, rc;

    tb_init(&t);
    tb_set_device_key(&t, sk);
    mf_sec_init(&sec, tb_crypto(&t), NULL, "dk2-0011223344556677");
    (void)mf_sec_start(&sec);
    (void)tb_import(&t, ssk, &k, srv);
    memcpy(sec.server_pub, srv, 65);
    sec.has_server = true;
    memset(pkt, 0x5a, sizeof(pkt));

    t0 = now_ns();
    rc = mf_seal_begin(&z, &sec, 1, 1, hdr, sizeof(hdr));
    t1 = now_ns();
    if (rc < 0) {
        printf("begin failed: %d\n", rc);
        return 1;
    }
    printf("begin: %.0f us on the host (%llu key generations, %llu ECDH)\n", (t1 - t0) / 1e3, t.calls_gen, t.calls_ecdh);
    t0 = now_ns();
    for (int i = 0; i < PACKETS; i++) {
        rc = mf_seal_add(&z, &sec, pkt, PKT);
        if (rc > 0) {
            blocks++;
        }
    }
    t1 = now_ns();
    printf("block: %.1f us each on the host over %d blocks of about %u packets (%u bytes of plaintext)\n", (t1 - t0) / 1e3 / blocks, blocks,
           (unsigned)(MF_SEAL_BLOCK_PT / (PKT + 2)), (unsigned)(MF_SEAL_BLOCK_PT / (PKT + 2)) * (PKT + 2));
    t1 = now_ns();
    for (int i = 0; i < 100000; i++) {
        mf_hmac_sha256(key, 32, msg, sizeof(msg), tmp);
        msg[0] = tmp[0];
    }
    t2 = now_ns();
    printf("hmac over %zu bytes with the portable C: %.2f us (%.2f ns a byte)\n", sizeof(msg), (t2 - t1) / 1e3 / 100000, (t2 - t1) / 100000 / sizeof(msg));
    tb_free(&t);
    return 0;
}
