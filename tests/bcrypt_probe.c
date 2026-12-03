/* bcrypt (CNG): algorithm providers and their properties, hashes and HMAC (known answers,
 * duplicate, reuse, one-shot, pseudo-handles), AES CBC / ECB with and without padding (SP 800-38A
 * and FIPS-197 known answers, IV chaining, padding errors, in-place, key blobs), AES-GCM (known
 * answers, short tags, tag mismatch), ECDH P-256 (fixed and generated keys, ECCPUBLICBLOB /
 * ECCPRIVATEBLOB, secret agreement, HASH and TRUNCATE KDFs), ECDSA P-256 / P-384 (known
 * signatures, sign and verify, tampering), the RNG, and what is not provided failing cleanly.
 * Vectors from Python's hashlib / cryptography, and real-Windows ECDH results; the status codes and
 * size rules follow what Wine's conformance tests record for Windows. */
#include <windows.h>
#include <bcrypt.h>
#include <stdio.h>
#include <string.h>

#ifndef STATUS_INVALID_SIGNATURE
#define STATUS_INVALID_SIGNATURE ((NTSTATUS)0xC000A000)
#endif
#ifndef STATUS_AUTH_TAG_MISMATCH
#define STATUS_AUTH_TAG_MISMATCH ((NTSTATUS)0xC000A002)
#endif
#define ST_NOT_FOUND ((NTSTATUS)0xC0000225)
#define ST_NOT_SUPPORTED ((NTSTATUS)0xC00000BB)
#define ST_INVALID_PARAMETER ((NTSTATUS)0xC000000D)
#define ST_INVALID_HANDLE ((NTSTATUS)0xC0000008)
#define ST_BUFFER_TOO_SMALL ((NTSTATUS)0xC0000023)
#define ST_INVALID_BUFFER_SIZE ((NTSTATUS)0xC0000206)
#define ST_DATA_ERROR ((NTSTATUS)0xC000003E)

#define ECDH_DA "c88f01f510d9ac3f70a292daa2316de544e9aab8afe84049c62a9c57862d1433"
#define ECDH_AX "dad0b65394221cf9b051e1feca5787d098dfe637fc90b9ef945d0c3772581180"
#define ECDH_AY "5271a0461cdb8252d61f1c456fa3e59ab1f45b33accf5f58389e0577b8990bb3"
#define ECDH_BX "6013a10f944d9768341fcde7d64eb6dfb046b8405681c731e0856bb4e0b19049"
#define ECDH_BY "eb6a68c4b34b1c2d1f0bebf5fc146dd9da5ae0ba1b5b8ba9e3dd492dcc0eebda"
#define ECDH_Z_LE "f04738b4562a1bc38bead614a641ba5e6f61af3ac0c0a1953df4dd23171bb5a2"
#define ECDH_HASH_SHA1 "54b795738a5874b7070743c00600ba4c8f5647b1"
#define ECDH_HASH_SHA256_PA "832d95c7675423c2fbd9d0a9e7abb50371043bd7b390d9b4af87d88ba0e4c59c"
#define ECDSA_P256_X "b99ca8448c1e4f05fe03984b8a485f1cab1e908b3863631e6608b3e6afa4907a"
#define ECDSA_P256_Y "171956a562731eb7271e04488b23b229cd6fc9ac34e9f9b070aabf466efe7ef5"
#define ECDSA_P256_SIG "a082bb460ac78c0c1258fee02da94ccf3bfb9b4913a78850909dd36573ad16509e77c4747d33ba62462f17321312c8097db1059a49f893192c1d3adcf425ada0"
#define ECDSA_P384_X "7d0f2091a1ac15a05c4985e99d7ffe8abb1b74d7396085b51cfe242d5b0d9d1cee7806497df1b7600a5c3d92d281a0fd"
#define ECDSA_P384_Y "0550ea5cd474dc55bf16572e8668eb31be537241e2e04de2222729863542fc344e4897c034d59c55ee2de630cd470e7a"
#define ECDSA_P384_SIG "59e2818a912a7ea47f71bb779702ad994748114f86b848dca098c0ed6a4221cdfe3f50ca9890714711b59f6cf93d4782a7244d8976895ae7d3f6a01a896d80ec6f4429d81e932aa69cd809a6e9d4c0063406c2578b31e161d45a958e77caa1a3"
#define GCM_CT "42831ec2217774244b7221b784d0d49ce3aa212f2c02a4e035c17e2329aca12e21d514b25466931c7d8f6a5aac84aa051ba30b396a0aac973d58e091"
#define GCM_TAG "5bc94fbc3221a5db94fae95ae7121a47"
#define GCM256_CT "266caf6cac8be27cee2cb7fcd89d104de2f6b501c6563d154c478ee064"
/* Real-Windows ECDH results (private blob, peer public blob, raw secret, SHA1 HASH KDF, SHA1 with two
 * KDF_SECRET_PREPEND buffers ca fe and f0 0d), as recorded by Wine's bcrypt conformance tests. */
#define WIN256_PRIV "45434b3220000000fbbd3d201b6d66b37c9f89f3e44116a5685277acab55b26cb02355cb9614fd0b1cefdf076d31af39ce8c8f9d75d07bea81dc40211f58225f7255fc588aeb885d020990d2e336acfe83136c881aab9bddaa8aee699a6a62866a136988b7d5a3cd"
#define WIN256_PUB "45434b312000000007619d49636b9694d18fd148cccf724dff43f4970fa38a72e9e0ba876dc36215ae65dd3151fc3bc959a10a92172b6455033e621dac3e37406a4cb6213f735cf5"
#define WIN256_RAW "48b011db694eb4f4f53ee19bca0004c89b69afd1af1fc2d7830ab7f84f24328e"
#define WIN256_SHA1 "1be7bf0f651ed007f9f477484839d0f8f3cefc89"
#define WIN256_SHA1_PRE "10995f01efa81882d26237abe07c62c7507fa6a0"
#define WIN384_PRIV "45434b3430000000c9cb3854a1e2b66013d9450d7690f949758176ac4396c10404da7672b11938bdaf960c4ec32967916caccc33511f82d517bfa294d7154f83e7a3b86dd07fbc8a30099e13aa2ef6de1c024a65f672b3f04f7f1ace4e94c5988974ad518f2b2517dc4a548a42da301ae36d774d3b339ae337d4065bb33f73b97e0b37028bed081003f869e32a4fbb206c5d24090dd98632"
#define WIN384_PUB "45434b3330000000d6c3ef4abb4ca227a196033b0a8301ffeb9af106ee83ce7caa6b7c431c8b3082998fc4860d1916b6abd19febf931dacdb9f8ea87a136af10988f9bcc6ce324b48237de1e045303c02a41e9500787b260e632534c8ea7800fad253b01a4d6e354"
#define WIN384_RAW "088cd1fa57b6f9799e0c71c3cba5b1fddebc6d7c8a5b26e8188061456a38f9132a8f4bfe750262e9b36ec552c9823853"
#define WIN384_SHA1 "78f807ab0035aa8c22d0e706fc0b7441eddc166c"
#define WIN384_SHA1_PRE "3de030d9e2dc61ad2621ada33eafd58eb6bc5a51"
#define WIN521_PRIV "45434b36420000000196b04e356fbe00b6c383539218da869e4b0fb20bc39fd89c188a935c91b24f567d0ef7f4df91c67400c7b859eb55c0b5267f6d4953023b3ca0571e1c7c5b08236801474d47cf05fe1826819db434fa507e0329a36e909c2769662c707bf9e7efac27bf1586f6ff2d99419e361fe93a997454f3c308b10028848284e3f432fd4867ae0801e2081deb27c298458b33203b215c7f56bda59958ea19f8bcf19e3900b92c2ab6193aafea4ba622b43509862e67e0fe810e6a686ab3323bf889457269f1e184d7ed"
#define WIN521_PUB "45434b354200000000fd72ca310876d908b7264a04bc731a04bb77f4e2fc3a880aa8728ffce9e35f7305f17f31ee159136e9ebedbe0e78a1284ec5cbbad80c9675447171004143df27910081cc568d8e32ae78fb3e847b3bf88e7b2773a4116124409bbed3c30ebb26ae5558d1ec14d313f26b2bc3f9a4509ecefe18a08b108068722e5ca0b3016b4326ad58"
#define WIN521_RAW "2dab9f38145d4965062204f9b325caf9e6dcc6e8f90bbf3c9df0089592dd928a9585e81c6d41b9e47b7aa56830488ec0bc2bc6e9759cedc3f53aa3d741ec2882ef01"
#define WIN521_SHA1 "7239735fc9261f8ee33011e14fc465c0def9e66a"
#define WIN521_SHA1_PRE "2e6f51c915fb9fd0ad9243dbc86bd9e61a5f52a6"
#define GCM256_TAG12 "3e8840975160c04e96d8e6e0"

static int fails;
static void check(int ok, const char *what)
{
    printf("%s %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok)
        fails++;
}

static void hex(const BYTE *p, ULONG n, char *out)
{
    for (ULONG i = 0; i < n; i++)
        sprintf(out + 2 * i, "%02x", p[i]);
    out[2 * n] = 0;
}

static int eq_hex(const BYTE *p, ULONG n, const char *want)
{
    char buf[1024];
    hex(p, n, buf);
    if (strcmp(buf, want)) {
        printf("     got  %s\n     want %s\n", buf, want);
        return 0;
    }
    return 1;
}

static ULONG unhex(const char *s, BYTE *out)
{
    ULONG n = 0;
    for (; s[0] && s[1]; s += 2)
        out[n++] = (BYTE)((s[0] <= '9' ? s[0] - '0' : (s[0] | 32) - 'a' + 10) * 16 +
                          (s[1] <= '9' ? s[1] - '0' : (s[1] | 32) - 'a' + 10));
    return n;
}

static DWORD dword_prop(BCRYPT_HANDLE h, LPCWSTR prop)
{
    DWORD v = 0xdeadbeef;
    ULONG got = 0;
    if (BCryptGetProperty(h, prop, (PUCHAR)&v, sizeof v, &got, 0) || got != 4)
        return 0xdeadbeef;
    return v;
}

static int digest_is(BCRYPT_ALG_HANDLE alg, const BYTE *key, ULONG keylen, const char *msg, const char *want)
{
    BCRYPT_HASH_HANDLE h = NULL;
    BYTE out[64];
    ULONG n = dword_prop(alg, BCRYPT_HASH_LENGTH);
    if (n > 64 || BCryptCreateHash(alg, &h, NULL, 0, (PUCHAR)key, keylen, 0))
        return 0;
    int ok = !BCryptHashData(h, (PUCHAR)msg, (ULONG)strlen(msg), 0) && !BCryptFinishHash(h, out, n, 0) &&
             eq_hex(out, n, want);
    BCryptDestroyHash(h);
    return ok;
}

static void test_hashes(void)
{
    static const struct {
        LPCWSTR id;
        DWORD len, block;
        const char *abc;
    } t[] = {
        {L"MD5", 16, 64, "900150983cd24fb0d6963f7d28e17f72"},
        {L"SHA1", 20, 64, "a9993e364706816aba3e25717850c26c9cd0d89d"},
        {L"SHA256", 32, 64, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"},
        {L"SHA384", 48, 128, "cb00753f45a35e8bb5a03d699ac65007272c32ab0eded1631a8b605a43ff5bed8086072ba1e7cc2358baeca134c825a7"},
        {L"SHA512", 64, 128, "ddaf35a193617abacc417349ae20413112e6fa4e89a97ea20a9eeee64b55d39a2192992a274fc1a836ba3c23a3feebbd454d4423643ce80e2a9ac94fa54ca49f"},
    };
    char what[96];
    for (int i = 0; i < 5; i++) {
        BCRYPT_ALG_HANDLE alg = NULL;
        sprintf(what, "open %ls", t[i].id);
        check(!BCryptOpenAlgorithmProvider(&alg, t[i].id, NULL, 0), what);
        sprintf(what, "%ls digest and block length", t[i].id);
        check(dword_prop(alg, BCRYPT_HASH_LENGTH) == t[i].len && dword_prop(alg, BCRYPT_HASH_BLOCK_LENGTH) == t[i].block,
              what);
        sprintf(what, "%ls ObjectLength", t[i].id);
        DWORD ol = dword_prop(alg, BCRYPT_OBJECT_LENGTH);
        check(ol && ol != 0xdeadbeef, what);
        sprintf(what, "%ls(\"abc\")", t[i].id);
        check(digest_is(alg, NULL, 0, "abc", t[i].abc), what);
        check(!BCryptCloseAlgorithmProvider(alg, 0), "close hash provider");
    }

    BCRYPT_ALG_HANDLE sha = NULL;
    BCryptOpenAlgorithmProvider(&sha, BCRYPT_SHA256_ALGORITHM, MS_PRIMITIVE_PROVIDER, 0);
    WCHAR name[32];
    ULONG got = 0;
    check(!BCryptGetProperty(sha, BCRYPT_ALGORITHM_NAME, (PUCHAR)name, sizeof name, &got, 0) && got == 14 &&
              !wcscmp(name, L"SHA256"),
          "AlgorithmName");
    got = 0;
    check(BCryptGetProperty(sha, BCRYPT_ALGORITHM_NAME, (PUCHAR)name, 4, &got, 0) == ST_BUFFER_TOO_SMALL && got == 14,
          "property buffer too small reports the size");
    check(!BCryptGetProperty(sha, BCRYPT_ALGORITHM_NAME, NULL, 0, &got, 0) && got == 14, "property size query");

    /* split data, duplicate in the middle, reuse after finish */
    BCRYPT_HASH_HANDLE h = NULL, d = NULL;
    BYTE out[32], out2[32];
    check(!BCryptCreateHash(sha, &h, NULL, 0, NULL, 0, 0), "create SHA-256 hash");
    BCryptHashData(h, (PUCHAR) "a", 1, 0);
    check(!BCryptDuplicateHash(h, &d, NULL, 0, 0), "duplicate hash");
    BCryptHashData(h, (PUCHAR) "bc", 2, 0);
    BCryptHashData(d, (PUCHAR) "bc", 2, 0);
    check(!BCryptFinishHash(h, out, 32, 0) && !BCryptFinishHash(d, out2, 32, 0) && !memcmp(out, out2, 32) &&
              eq_hex(out, 32, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"),
          "split data and duplicate agree");
    check(BCryptFinishHash(h, out, 31, 0) == ST_INVALID_PARAMETER, "finish with a wrong size fails");
    BCryptHashData(h, (PUCHAR) "abc", 3, 0);
    check(!BCryptFinishHash(h, out, 32, 0) && eq_hex(out, 32, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"),
          "hash object restarts after finish");
    BCryptDestroyHash(d);
    BCryptDestroyHash(h);
    check(!BCryptHash(BCRYPT_SHA256_ALG_HANDLE, NULL, 0, (PUCHAR) "abc", 3, out, 32) &&
              eq_hex(out, 32, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"),
          "BCryptHash on the SHA-256 pseudo-handle");
    BCryptCloseAlgorithmProvider(sha, 0);

    /* HMAC: RFC 4231 test case 2 and RFC 2202 */
    BCRYPT_ALG_HANDLE hm = NULL;
    check(!BCryptOpenAlgorithmProvider(&hm, BCRYPT_SHA256_ALGORITHM, NULL, BCRYPT_ALG_HANDLE_HMAC_FLAG), "open HMAC-SHA256");
    check(digest_is(hm, (const BYTE *)"Jefe", 4, "what do ya want for nothing?",
                    "5bdcc146bf60754e6a042426089575c75a003f089d2739839dec58b964ec3843"),
          "HMAC-SHA256 RFC 4231 case 2");
    BCryptCloseAlgorithmProvider(hm, 0);
    check(!BCryptOpenAlgorithmProvider(&hm, BCRYPT_SHA1_ALGORITHM, NULL, BCRYPT_ALG_HANDLE_HMAC_FLAG), "open HMAC-SHA1");
    check(digest_is(hm, (const BYTE *)"Jefe", 4, "what do ya want for nothing?", "effcdf6ae5eb2fa2d27416d5f184df9c259a7c79"),
          "HMAC-SHA1 RFC 2202 case 2");
    BCryptCloseAlgorithmProvider(hm, 0);
    check(BCryptHash(BCRYPT_HMAC_SHA512_ALG_HANDLE, (PUCHAR) "Jefe", 4, (PUCHAR) "what do ya want for nothing?", 28, out2, 0) != 0,
          "BCryptHash with a wrong output size fails");
}

static BCRYPT_KEY_HANDLE aes_key(BCRYPT_ALG_HANDLE alg, const char *keyhex)
{
    BYTE k[32];
    ULONG n = unhex(keyhex, k);
    BCRYPT_KEY_HANDLE key = NULL;
    if (BCryptGenerateSymmetricKey(alg, &key, NULL, 0, k, n, 0))
        return NULL;
    return key;
}

static void test_aes(void)
{
    BCRYPT_ALG_HANDLE alg = NULL;
    check(!BCryptOpenAlgorithmProvider(&alg, BCRYPT_AES_ALGORITHM, NULL, 0), "open AES");
    WCHAR mode[32];
    ULONG got = 0;
    check(!BCryptGetProperty(alg, BCRYPT_CHAINING_MODE, (PUCHAR)mode, sizeof mode, &got, 0) &&
              !wcscmp(mode, BCRYPT_CHAIN_MODE_CBC),
          "AES defaults to CBC");
    check(dword_prop(alg, BCRYPT_BLOCK_LENGTH) == 16, "AES BlockLength");
    BCRYPT_KEY_LENGTHS_STRUCT kl;
    check(!BCryptGetProperty(alg, BCRYPT_KEY_LENGTHS, (PUCHAR)&kl, sizeof kl, &got, 0) && kl.dwMinLength == 128 &&
              kl.dwMaxLength == 256 && kl.dwIncrement == 64,
          "AES KeyLengths");
    check(BCryptGetProperty(alg, BCRYPT_AUTH_TAG_LENGTH, (PUCHAR)&kl, sizeof kl, &got, 0) != 0,
          "no AuthTagLength in CBC mode");

    /* SP 800-38A F.2.1 CBC-AES128 */
    BCRYPT_KEY_HANDLE key = aes_key(alg, "2b7e151628aed2a6abf7158809cf4f3c");
    check(key != NULL, "AES-128 key");
    check(dword_prop(key, BCRYPT_KEY_LENGTH) == 128, "key KeyLength");
    BYTE pt[64], buf[96], iv[16];
    unhex("6bc1bee22e409f96e93d7e117393172aae2d8a571e03ac9c9eb76fac45af8e5130c81c46a35ce411e5fbc1191a0a52eff69f2445df4f9b17ad2b417be66c3710", pt);
    unhex("000102030405060708090a0b0c0d0e0f", iv);
    ULONG n = 0;
    check(!BCryptEncrypt(key, pt, 64, NULL, iv, 16, NULL, 0, &n, 0) && n == 64, "CBC size query");
    check(!BCryptEncrypt(key, pt, 32, NULL, iv, 16, buf, sizeof buf, &n, 0) && n == 32 &&
              !BCryptEncrypt(key, pt + 32, 32, NULL, iv, 16, buf + 32, sizeof buf - 32, &n, 0),
          "CBC encrypt in two calls");
    check(eq_hex(buf, 64, "7649abac8119b246cee98e9b12e9197d5086cb9b507219ee95db113a917678b273bed6b8e3c1743b7116e69e222295163ff1caa1681fac09120eca307586e1a7"),
          "SP 800-38A CBC-AES128 ciphertext");
    check(eq_hex(iv, 16, "3ff1caa1681fac09120eca307586e1a7"), "IV holds the last ciphertext block");
    unhex("000102030405060708090a0b0c0d0e0f", iv);
    check(!BCryptDecrypt(key, buf, 64, NULL, iv, 16, buf, 64, &n, 0) && n == 64 && !memcmp(buf, pt, 64),
          "CBC decrypt in place");
    n = 0;
    check(BCryptEncrypt(key, pt, 17, NULL, iv, 16, buf, sizeof buf, &n, 0) == ST_INVALID_BUFFER_SIZE && n == 17,
          "unpadded partial block fails, reporting the input size");
    /* the key keeps the chaining state of every call: a NULL IV continues after the last block */
    unhex("000102030405060708090a0b0c0d0e0f", iv);
    check(!BCryptEncrypt(key, pt, 16, NULL, iv, 16, buf, 16, &n, 0) && !BCryptEncrypt(key, pt + 16, 16, NULL, NULL, 0, buf + 16, 16, &n, 0) &&
              eq_hex(buf, 32, "7649abac8119b246cee98e9b12e9197d5086cb9b507219ee95db113a917678b2"),
          "NULL IV continues the chain of the previous call");

    /* padding */
    unhex("000102030405060708090a0b0c0d0e0f", iv);
    check(!BCryptEncrypt(key, pt, 20, NULL, iv, 16, NULL, 0, &n, BCRYPT_BLOCK_PADDING) && n == 32, "padded size query");
    check(BCryptEncrypt(key, pt, 20, NULL, iv, 16, buf, 16, &n, BCRYPT_BLOCK_PADDING) == ST_BUFFER_TOO_SMALL,
          "padded output too small");
    check(!BCryptEncrypt(key, pt, 20, NULL, iv, 16, buf, sizeof buf, &n, BCRYPT_BLOCK_PADDING) && n == 32, "padded encrypt");
    unhex("000102030405060708090a0b0c0d0e0f", iv);
    BYTE back[64];
    check(BCryptDecrypt(key, buf, 32, NULL, iv, 16, back, 15, &n, BCRYPT_BLOCK_PADDING) == ST_BUFFER_TOO_SMALL && n == 32,
          "padded decrypt without room for all but the last block");
    check(BCryptDecrypt(key, buf, 32, NULL, iv, 16, back, 19, &n, BCRYPT_BLOCK_PADDING) == ST_BUFFER_TOO_SMALL && n == 20,
          "padded decrypt without room for the plaintext reports its size");
    check(eq_hex(iv, 16, "000102030405060708090a0b0c0d0e0f"), "a failed call leaves the IV alone");
    check(!BCryptDecrypt(key, buf, 32, NULL, iv, 16, back, sizeof back, &n, BCRYPT_BLOCK_PADDING) && n == 20 &&
              !memcmp(back, pt, 20),
          "padded decrypt strips the padding");
    unhex("000102030405060708090a0b0c0d0e0f", iv);
    check(!BCryptEncrypt(key, pt, 16, NULL, iv, 16, buf, sizeof buf, &n, BCRYPT_BLOCK_PADDING) && n == 32,
          "whole block gets a full padding block");
    unhex("000102030405060708090a0b0c0d0e0f", iv);
    buf[31] ^= 0x55;
    check(BCryptDecrypt(key, buf, 32, NULL, iv, 16, back, sizeof back, &n, BCRYPT_BLOCK_PADDING) == ST_DATA_ERROR,
          "bad padding fails");

    /* key blob round trip */
    BYTE blob[64];
    check(!BCryptExportKey(key, NULL, BCRYPT_KEY_DATA_BLOB, NULL, 0, &n, 0) && n == 12 + 16, "KeyDataBlob size");
    check(!BCryptExportKey(key, NULL, BCRYPT_KEY_DATA_BLOB, blob, sizeof blob, &n, 0) &&
              ((BCRYPT_KEY_DATA_BLOB_HEADER *)blob)->dwMagic == BCRYPT_KEY_DATA_BLOB_MAGIC &&
              eq_hex(blob + 12, 16, "2b7e151628aed2a6abf7158809cf4f3c"),
          "KeyDataBlob export");
    BCRYPT_KEY_HANDLE k2 = NULL;
    check(!BCryptImportKey(alg, NULL, BCRYPT_KEY_DATA_BLOB, &k2, NULL, 0, blob, n, 0), "KeyDataBlob import");
    unhex("000102030405060708090a0b0c0d0e0f", iv);
    check(!BCryptEncrypt(k2, pt, 16, NULL, iv, 16, buf, sizeof buf, &n, 0) &&
              eq_hex(buf, 16, "7649abac8119b246cee98e9b12e9197d"),
          "imported key encrypts the same");
    BCryptDestroyKey(k2);
    BCryptDestroyKey(key);

    /* ECB, FIPS-197 C.3 */
    check(!BCryptSetProperty(alg, BCRYPT_CHAINING_MODE, (PUCHAR)BCRYPT_CHAIN_MODE_ECB, sizeof BCRYPT_CHAIN_MODE_ECB, 0),
          "set ECB on the provider");
    key = aes_key(alg, "000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f");
    unhex("00112233445566778899aabbccddeeff", pt);
    check(!BCryptEncrypt(key, pt, 16, NULL, NULL, 0, buf, 16, &n, 0) && eq_hex(buf, 16, "8ea2b7ca516745bfeafc49904b496089"),
          "FIPS-197 AES-256 ECB");
    check(!BCryptDecrypt(key, buf, 16, NULL, NULL, 0, buf, 16, &n, 0) && !memcmp(buf, pt, 16), "AES-256 ECB decrypt");
    n = 0;
    check(BCryptEncrypt(key, pt, 16, NULL, iv, 16, buf, 16, &n, 0) == ST_INVALID_PARAMETER && n == 16, "ECB takes no IV");
    BCryptDestroyKey(key);
    check(BCryptSetProperty(alg, BCRYPT_CHAINING_MODE, (PUCHAR)BCRYPT_CHAIN_MODE_CFB, sizeof BCRYPT_CHAIN_MODE_CFB, 0) ==
              ST_NOT_SUPPORTED,
          "CFB is not provided");

    /* GCM, from the GCM specification (test case 4) */
    check(!BCryptSetProperty(alg, BCRYPT_CHAINING_MODE, (PUCHAR)BCRYPT_CHAIN_MODE_GCM, sizeof BCRYPT_CHAIN_MODE_GCM, 0),
          "set GCM on the provider");
    check(!BCryptGetProperty(alg, BCRYPT_AUTH_TAG_LENGTH, (PUCHAR)&kl, sizeof kl, &got, 0) && kl.dwMinLength == 12 &&
              kl.dwMaxLength == 16,
          "GCM AuthTagLength");
    key = aes_key(alg, "feffe9928665731c6d6a8f9467308308");
    check(BCryptGetProperty(key, BCRYPT_AUTH_TAG_LENGTH, (PUCHAR)&kl, sizeof kl, &got, 0) == ST_NOT_SUPPORTED,
          "no AuthTagLength on a GCM key");
    BYTE nonce[12], aad[20], tag[16], gpt[60], gct[60];
    unhex("cafebabefacedbaddecaf888", nonce);
    unhex("feedfacedeadbeeffeedfacedeadbeefabaddad2", aad);
    unhex("d9313225f88406e5a55909c5aff5269a86a7a9531534f7da2e4c303d8a318a721c3c0c95956809532fcf0e2449a6b525b16aedf5aa0de657ba637b39", gpt);
    BCRYPT_AUTHENTICATED_CIPHER_MODE_INFO ai;
    BCRYPT_INIT_AUTH_MODE_INFO(ai);
    ai.pbNonce = nonce;
    ai.cbNonce = 12;
    ai.pbAuthData = aad;
    ai.cbAuthData = 20;
    ai.pbTag = tag;
    ai.cbTag = 16;
    check(!BCryptEncrypt(key, gpt, 60, &ai, NULL, 0, gct, 60, &n, 0) && n == 60, "GCM encrypt");
    check(eq_hex(gct, 60, GCM_CT) && eq_hex(tag, 16, GCM_TAG), "GCM test case 4 ciphertext and tag");
    BYTE gback[60];
    check(!BCryptDecrypt(key, gct, 60, &ai, NULL, 0, gback, 60, &n, 0) && !memcmp(gback, gpt, 60), "GCM decrypt");
    tag[0] ^= 1;
    check(BCryptDecrypt(key, gct, 60, &ai, NULL, 0, gback, 60, &n, 0) == STATUS_AUTH_TAG_MISMATCH, "GCM tag mismatch");
    ai.pbAuthData = NULL;
    ai.cbAuthData = 0;
    check(BCryptEncrypt(key, gpt, 60, NULL, NULL, 0, gct, 60, &n, 0) == ST_INVALID_PARAMETER, "GCM needs the mode info");
    check(BCryptEncrypt(key, gpt, 60, &ai, NULL, 0, gct, 60, &n, BCRYPT_BLOCK_PADDING) == ST_BUFFER_TOO_SMALL &&
              BCryptEncrypt(key, gpt, 60, &ai, NULL, 0, gct, 64, &n, BCRYPT_BLOCK_PADDING) == ST_INVALID_PARAMETER,
          "GCM refuses padding");
    BCryptDestroyKey(key);

    key = aes_key(alg, "000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f");
    unhex("000102030405060708090a0b", nonce);
    ai.cbTag = 12;
    ai.pbTag = tag;
    const char *msg = "anywin gcm with a 256-bit key";
    check(!BCryptEncrypt(key, (PUCHAR)msg, 29, &ai, NULL, 0, gct, 60, &n, 0) && eq_hex(gct, 29, GCM256_CT) &&
              eq_hex(tag, 12, GCM256_TAG12),
          "AES-256-GCM, no AAD, 12-byte tag");
    ai.cbTag = 8;
    check(BCryptEncrypt(key, (PUCHAR)msg, 29, &ai, NULL, 0, gct, 60, &n, 0) == ST_INVALID_PARAMETER, "8-byte GCM tag refused");
    BCryptDestroyKey(key);
    BCryptCloseAlgorithmProvider(alg, 0);

    /* a secret longer than 32 bytes gives an AES-256 key from its first 32 */
    BYTE k33[33];
    for (int i = 0; i < 33; i++)
        k33[i] = (BYTE)i;
    key = NULL;
    check(!BCryptGenerateSymmetricKey(BCRYPT_AES_ECB_ALG_HANDLE, &key, NULL, 0, k33, 33, 0) &&
              dword_prop(key, BCRYPT_KEY_LENGTH) == 256 && !BCryptEncrypt(key, pt, 16, NULL, NULL, 0, buf, 16, &n, 0) &&
              eq_hex(buf, 16, "8ea2b7ca516745bfeafc49904b496089"),
          "33-byte secret: AES-256 from the first 32 bytes");
    BCryptDestroyKey(key);
    check(BCryptGenerateSymmetricKey(BCRYPT_AES_ECB_ALG_HANDLE, &key, NULL, 0, k33, 1, 0) == ST_INVALID_PARAMETER,
          "1-byte secret refused");

    /* the AES-GCM pseudo-handle */
    key = NULL;
    BYTE k16[16] = {0};
    check(!BCryptGenerateSymmetricKey(BCRYPT_AES_GCM_ALG_HANDLE, &key, NULL, 0, k16, 16, 0) &&
              !BCryptGetProperty(key, BCRYPT_CHAINING_MODE, (PUCHAR)mode, sizeof mode, &got, 0) &&
              !wcscmp(mode, BCRYPT_CHAIN_MODE_GCM),
          "AES-GCM pseudo-handle key");
    BCryptDestroyKey(key);
}

/* BCRYPT_ECCKEY_BLOB + X + Y (+ d) */
static ULONG ecc_blob(BYTE *blob, ULONG magic, const char *x, const char *y, const char *d)
{
    BCRYPT_ECCKEY_BLOB *h = (BCRYPT_ECCKEY_BLOB *)blob;
    ULONG n = unhex(x, blob + 8);
    unhex(y, blob + 8 + n);
    if (d)
        unhex(d, blob + 8 + 2 * n);
    h->dwMagic = magic;
    h->cbKey = n;
    return 8 + (d ? 3 : 2) * n;
}

static void test_ecdh(void)
{
    BCRYPT_ALG_HANDLE alg = NULL;
    check(!BCryptOpenAlgorithmProvider(&alg, BCRYPT_ECDH_P256_ALGORITHM, NULL, 0), "open ECDH_P256");
    BYTE blob[8 + 3 * 66], out[128];
    ULONG n, len;

    /* fixed keys: our private key, the peer's public key */
    BCRYPT_KEY_HANDLE priv = NULL, pub = NULL;
    len = ecc_blob(blob, BCRYPT_ECDH_PRIVATE_P256_MAGIC, ECDH_AX, ECDH_AY, ECDH_DA);
    check(!BCryptImportKeyPair(alg, NULL, BCRYPT_ECCPRIVATE_BLOB, &priv, blob, len, 0), "import ECCPRIVATEBLOB");
    check(dword_prop(priv, BCRYPT_KEY_LENGTH) == 256, "ECDH key length");
    len = ecc_blob(blob, BCRYPT_ECDH_PUBLIC_P256_MAGIC, ECDH_BX, ECDH_BY, NULL);
    check(!BCryptImportKeyPair(alg, NULL, BCRYPT_ECCPUBLIC_BLOB, &pub, blob, len, 0), "import ECCPUBLICBLOB");
    blob[8 + 63] ^= 1;
    BCRYPT_KEY_HANDLE bad = NULL;
    check(BCryptImportKeyPair(alg, NULL, BCRYPT_ECCPUBLIC_BLOB, &bad, blob, len, 0) == ST_INVALID_PARAMETER,
          "a point off the curve is refused");
    len = ecc_blob(blob, BCRYPT_ECDH_PRIVATE_P256_MAGIC, ECDH_BX, ECDH_BY, ECDH_DA);
    check(BCryptImportKeyPair(alg, NULL, BCRYPT_ECCPRIVATE_BLOB, &bad, blob, len, 0) == ST_INVALID_PARAMETER,
          "a private key that does not match its public key is refused");

    check(!BCryptExportKey(priv, NULL, BCRYPT_ECCPUBLIC_BLOB, NULL, 0, &n, 0) && n == 8 + 64, "ECCPUBLICBLOB size");
    check(!BCryptExportKey(priv, NULL, BCRYPT_ECCPUBLIC_BLOB, out, sizeof out, &n, 0) &&
              ((BCRYPT_ECCKEY_BLOB *)out)->dwMagic == BCRYPT_ECDH_PUBLIC_P256_MAGIC &&
              ((BCRYPT_ECCKEY_BLOB *)out)->cbKey == 32 && eq_hex(out + 8, 32, ECDH_AX) && eq_hex(out + 40, 32, ECDH_AY),
          "ECCPUBLICBLOB export");
    check(!BCryptExportKey(priv, NULL, BCRYPT_ECCPRIVATE_BLOB, out, sizeof out, &n, 0) && n == 8 + 96 &&
              ((BCRYPT_ECCKEY_BLOB *)out)->dwMagic == BCRYPT_ECDH_PRIVATE_P256_MAGIC && eq_hex(out + 72, 32, ECDH_DA),
          "ECCPRIVATEBLOB export");
    check(BCryptExportKey(pub, NULL, BCRYPT_ECCPRIVATE_BLOB, out, sizeof out, &n, 0) != 0,
          "no private blob from a public key");

    BCRYPT_SECRET_HANDLE sec = NULL;
    check(!BCryptSecretAgreement(priv, pub, &sec, 0), "secret agreement");
    check(!BCryptDeriveKey(sec, BCRYPT_KDF_RAW_SECRET, NULL, NULL, 0, &n, 0) && n == 32, "TRUNCATE size");
    check(!BCryptDeriveKey(sec, BCRYPT_KDF_RAW_SECRET, NULL, out, 32, &n, 0) && eq_hex(out, 32, ECDH_Z_LE),
          "raw secret is little-endian");
    check(!BCryptDeriveKey(sec, BCRYPT_KDF_HASH, NULL, NULL, 0, &n, 0) && n == 20, "HASH KDF defaults to SHA1 (size)");
    check(!BCryptDeriveKey(sec, BCRYPT_KDF_HASH, NULL, out, sizeof out, &n, 0) && n == 20 && eq_hex(out, 20, ECDH_HASH_SHA1),
          "HASH KDF, SHA1");
    BCryptBuffer bufs[3] = {
        {sizeof BCRYPT_SHA256_ALGORITHM, KDF_HASH_ALGORITHM, (PVOID)BCRYPT_SHA256_ALGORITHM},
        {3, KDF_SECRET_PREPEND, (PVOID) "pre"},
        {3, KDF_SECRET_APPEND, (PVOID) "app"},
    };
    BCryptBufferDesc desc = {BCRYPTBUFFER_VERSION, 3, bufs};
    /* hash(prepend || Z || append), as documented (Wine leaves the append out) */
    check(!BCryptDeriveKey(sec, BCRYPT_KDF_HASH, &desc, out, sizeof out, &n, 0) && n == 32 &&
              eq_hex(out, 32, ECDH_HASH_SHA256_PA),
          "HASH KDF, SHA256 with prepend and append");
    check(!BCryptDeriveKey(sec, BCRYPT_KDF_HASH, &desc, out, 10, &n, 0) && n == 10 && eq_hex(out, 10, "832d95c7675423c2fbd9"),
          "HASH KDF cut to the output size");
    bufs[0].pvBuffer = (PVOID)BCRYPT_RNG_ALGORITHM;
    bufs[0].cbBuffer = sizeof BCRYPT_RNG_ALGORITHM;
    check(BCryptDeriveKey(sec, BCRYPT_KDF_HASH, &desc, NULL, 0, &n, 0) == ST_NOT_SUPPORTED, "HASH KDF with a non-hash");
    check(BCryptDeriveKey(sec, L"SP800_56A_CONCAT", NULL, out, sizeof out, &n, 0) == ST_NOT_SUPPORTED,
          "an unprovided KDF fails cleanly");
    check(!BCryptDestroySecret(sec), "destroy secret");
    BCryptDestroyKey(pub);
    BCryptDestroyKey(priv);

    /* generated pairs agree both ways */
    BCRYPT_KEY_HANDLE a = NULL, b = NULL, apub = NULL, bpub = NULL;
    check(BCryptGenerateKeyPair(alg, &a, 384, 0) == ST_INVALID_PARAMETER, "wrong key size refused");
    check(!BCryptGenerateKeyPair(alg, &a, 256, 0) && !BCryptFinalizeKeyPair(a, 0), "generate key pair A");
    check(!BCryptGenerateKeyPair(alg, &b, 256, 0) && !BCryptFinalizeKeyPair(b, 0), "generate key pair B");
    BYTE pa[8 + 64], pb[8 + 64], za[32], zb[32];
    BCryptExportKey(a, NULL, BCRYPT_ECCPUBLIC_BLOB, pa, sizeof pa, &n, 0);
    BCryptExportKey(b, NULL, BCRYPT_ECCPUBLIC_BLOB, pb, sizeof pb, &n, 0);
    check(!BCryptImportKeyPair(alg, NULL, BCRYPT_ECCPUBLIC_BLOB, &apub, pa, sizeof pa, 0) &&
              !BCryptImportKeyPair(alg, NULL, BCRYPT_ECCPUBLIC_BLOB, &bpub, pb, sizeof pb, 0),
          "exchange public blobs");
    BCRYPT_SECRET_HANDLE sa = NULL, sb = NULL;
    check(!BCryptSecretAgreement(a, bpub, &sa, 0) && !BCryptSecretAgreement(b, apub, &sb, 0), "agreement both ways");
    BCryptDeriveKey(sa, BCRYPT_KDF_RAW_SECRET, NULL, za, 32, &n, 0);
    BCryptDeriveKey(sb, BCRYPT_KDF_RAW_SECRET, NULL, zb, 32, &n, 0);
    check(!memcmp(za, zb, 32), "both sides derive the same secret");
    check(BCryptSecretAgreement(apub, bpub, &sa, 0) == ST_INVALID_PARAMETER, "agreement needs a private key");
    BCryptDestroySecret(sa);
    BCryptDestroySecret(sb);
    BCryptDestroyKey(a);
    BCryptDestroyKey(b);
    BCryptDestroyKey(apub);
    BCryptDestroyKey(bpub);
    BCryptCloseAlgorithmProvider(alg, 0);
}

static void test_ecdsa(const wchar_t *id, ULONG magic, const char *x, const char *y, const char *sighex, LPCWSTR hashid,
                       ULONG bits)
{
    char what[96];
    BCRYPT_ALG_HANDLE alg = NULL;
    sprintf(what, "open %ls", id);
    check(!BCryptOpenAlgorithmProvider(&alg, id, NULL, 0), what);
    BYTE blob[8 + 3 * 66], sig[132], hash[64];
    ULONG len = ecc_blob(blob, magic, x, y, NULL), n, hl;
    BCRYPT_KEY_HANDLE pub = NULL;
    ((BCRYPT_ECCKEY_BLOB *)blob)->dwMagic = magic - 0x00080000; /* the ECDH magic of the same curve: ECS1 -> ECK1 */
    sprintf(what, "%ls refuses an ECDH blob", id);
    check(BCryptImportKeyPair(alg, NULL, BCRYPT_ECCPUBLIC_BLOB, &pub, blob, len, 0) == ST_INVALID_PARAMETER, what);
    ((BCRYPT_ECCKEY_BLOB *)blob)->dwMagic = magic;
    sprintf(what, "%ls import public key", id);
    check(!BCryptImportKeyPair(alg, NULL, BCRYPT_ECCPUBLIC_BLOB, &pub, blob, len, 0), what);
    BCRYPT_ALG_HANDLE ha = NULL;
    BCryptOpenAlgorithmProvider(&ha, hashid, NULL, 0);
    hl = dword_prop(ha, BCRYPT_HASH_LENGTH);
    BCryptHash(ha, NULL, 0, (PUCHAR) "anywin ecdsa", 12, hash, hl);
    BCryptCloseAlgorithmProvider(ha, 0);
    ULONG sl = unhex(sighex, sig);
    sprintf(what, "%ls verifies a known signature", id);
    check(!BCryptVerifySignature(pub, NULL, hash, hl, sig, sl, 0), what);
    sig[sl - 1] ^= 1;
    sprintf(what, "%ls rejects a tampered signature", id);
    check(BCryptVerifySignature(pub, NULL, hash, hl, sig, sl, 0) == STATUS_INVALID_SIGNATURE, what);
    sig[sl - 1] ^= 1;
    hash[0] ^= 1;
    sprintf(what, "%ls rejects another hash", id);
    check(BCryptVerifySignature(pub, NULL, hash, hl, sig, sl, 0) == STATUS_INVALID_SIGNATURE, what);
    BCryptDestroyKey(pub);

    BCRYPT_KEY_HANDLE k = NULL;
    sprintf(what, "%ls generate, sign and verify", id);
    check(!BCryptGenerateKeyPair(alg, &k, bits, 0) && !BCryptFinalizeKeyPair(k, 0) &&
              !BCryptSignHash(k, NULL, hash, hl, NULL, 0, &n, 0) && n == sl &&
              !BCryptSignHash(k, NULL, hash, hl, sig, sizeof sig, &n, 0) &&
              !BCryptVerifySignature(k, NULL, hash, hl, sig, n, 0),
          what);
    sprintf(what, "%ls SignatureLength", id);
    check(dword_prop(k, BCRYPT_SIGNATURE_LENGTH) == sl, what);
    BCryptDestroyKey(k);
    BCryptCloseAlgorithmProvider(alg, 0);
}

/* real-Windows results for the three curves */
static void test_ecdh_windows(const wchar_t *id, const char *privhex, const char *pubhex, const char *raw,
                              const char *sha1, const char *sha1pre)
{
    char what[96];
    BCRYPT_ALG_HANDLE alg = NULL;
    BCRYPT_KEY_HANDLE priv = NULL, pub = NULL;
    BCRYPT_SECRET_HANDLE sec = NULL;
    BYTE blob[8 + 3 * 66], blob2[8 + 3 * 66], out[66];
    ULONG len, n;
    BCryptOpenAlgorithmProvider(&alg, id, NULL, 0);
    len = unhex(privhex, blob);
    sprintf(what, "%ls: Windows private blob imports and exports unchanged", id);
    check(!BCryptImportKeyPair(alg, NULL, BCRYPT_ECCPRIVATE_BLOB, &priv, blob, len, 0) &&
              !BCryptExportKey(priv, NULL, BCRYPT_ECCPRIVATE_BLOB, blob2, sizeof blob2, &n, 0) && n == len &&
              !memcmp(blob, blob2, len),
          what);
    len = unhex(pubhex, blob);
    sprintf(what, "%ls: Windows public blob imports", id);
    check(!BCryptImportKeyPair(alg, NULL, BCRYPT_ECCPUBLIC_BLOB, &pub, blob, len, 0), what);
    sprintf(what, "%ls: secret agreement", id);
    check(!BCryptSecretAgreement(priv, pub, &sec, 0), what);
    sprintf(what, "%ls: raw secret as on Windows", id);
    check(!BCryptDeriveKey(sec, BCRYPT_KDF_RAW_SECRET, NULL, out, sizeof out, &n, 0) && eq_hex(out, n, raw), what);
    BCryptBuffer bufs[3] = {
        {sizeof BCRYPT_SHA1_ALGORITHM, KDF_HASH_ALGORITHM, (PVOID)BCRYPT_SHA1_ALGORITHM},
        {2, KDF_SECRET_PREPEND, (PVOID) "\xca\xfe"},
        {2, KDF_SECRET_PREPEND, (PVOID) "\xf0\x0d"},
    };
    BCryptBufferDesc desc = {BCRYPTBUFFER_VERSION, 1, bufs};
    sprintf(what, "%ls: HASH KDF as on Windows", id);
    check(!BCryptDeriveKey(sec, BCRYPT_KDF_HASH, &desc, out, sizeof out, &n, 0) && n == 20 && eq_hex(out, 20, sha1), what);
    desc.cBuffers = 3;
    sprintf(what, "%ls: two prepends as on Windows", id);
    check(!BCryptDeriveKey(sec, BCRYPT_KDF_HASH, &desc, out, sizeof out, &n, 0) && n == 20 && eq_hex(out, 20, sha1pre),
          what);
    sprintf(what, "%ls: the raw secret ignores a parameter list", id);
    check(!BCryptDeriveKey(sec, BCRYPT_KDF_RAW_SECRET, &desc, out, sizeof out, &n, 0) && eq_hex(out, n, raw), what);
    BCryptDestroySecret(sec);
    BCryptDestroyKey(pub);
    BCryptDestroyKey(priv);
    BCryptCloseAlgorithmProvider(alg, 0);
}

static void test_misc(void)
{
    BCRYPT_ALG_HANDLE alg = NULL;
    BYTE a[32] = {0}, b[32] = {0};
    check(!BCryptOpenAlgorithmProvider(&alg, BCRYPT_RNG_ALGORITHM, NULL, 0), "open RNG");
    check(!BCryptGenRandom(alg, a, 32, 0) && !BCryptGenRandom(alg, b, 32, 0) && memcmp(a, b, 32), "RNG handle");
    check(!BCryptGenRandom(BCRYPT_RNG_ALG_HANDLE, a, 32, 0), "RNG pseudo-handle");
    check(BCryptGenRandom(NULL, a, 32, 0) == ST_INVALID_HANDLE, "RNG needs a handle");
    check(!BCryptGenRandom(NULL, a, 32, BCRYPT_USE_SYSTEM_PREFERRED_RNG), "system-preferred RNG");
    BCryptCloseAlgorithmProvider(alg, 0);
    check(BCryptOpenAlgorithmProvider(&alg, BCRYPT_RSA_ALGORITHM, NULL, 0) == ST_NOT_FOUND, "RSA is not provided");
    check(BCryptOpenAlgorithmProvider(&alg, L"NOPE", NULL, 0) == ST_NOT_FOUND, "unknown algorithm");
    check(BCryptOpenAlgorithmProvider(&alg, BCRYPT_AES_ALGORITHM, NULL, BCRYPT_ALG_HANDLE_HMAC_FLAG) == ST_NOT_SUPPORTED,
          "HMAC flag on a cipher");
    check(BCryptCreateHash(BCRYPT_AES_CBC_ALG_HANDLE, (BCRYPT_HASH_HANDLE *)&alg, NULL, 0, NULL, 0, 0) == ST_NOT_SUPPORTED,
          "no hash from a cipher");
    check(BCryptDestroyKey(NULL) == ST_INVALID_HANDLE && BCryptDestroyHash(NULL) == ST_INVALID_PARAMETER,
          "null handles are refused (BCryptDestroyHash with STATUS_INVALID_PARAMETER)");
}

int main(void)
{
    test_hashes();
    test_aes();
    test_ecdh();
    test_ecdsa(BCRYPT_ECDSA_P256_ALGORITHM, BCRYPT_ECDSA_PUBLIC_P256_MAGIC, ECDSA_P256_X, ECDSA_P256_Y, ECDSA_P256_SIG,
               BCRYPT_SHA256_ALGORITHM, 256);
    test_ecdsa(BCRYPT_ECDSA_P384_ALGORITHM, BCRYPT_ECDSA_PUBLIC_P384_MAGIC, ECDSA_P384_X, ECDSA_P384_Y, ECDSA_P384_SIG,
               BCRYPT_SHA384_ALGORITHM, 384);
    test_ecdh_windows(BCRYPT_ECDH_P256_ALGORITHM, WIN256_PRIV, WIN256_PUB, WIN256_RAW, WIN256_SHA1, WIN256_SHA1_PRE);
    test_ecdh_windows(BCRYPT_ECDH_P384_ALGORITHM, WIN384_PRIV, WIN384_PUB, WIN384_RAW, WIN384_SHA1, WIN384_SHA1_PRE);
    test_ecdh_windows(BCRYPT_ECDH_P521_ALGORITHM, WIN521_PRIV, WIN521_PUB, WIN521_RAW, WIN521_SHA1, WIN521_SHA1_PRE);
    test_misc();
    printf(fails ? "bcrypt: %d failures\n" : "bcrypt: ok\n", fails);
    return fails != 0;
}
