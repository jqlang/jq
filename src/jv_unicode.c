#include <stdio.h>
#include <assert.h>
#include <stdint.h>
#include <string.h>
#include "jv_unicode.h"
#include "jv_utf8_tables.h"

// jvp_utf8_backtrack returns the beginning of the last codepoint in the
// string, assuming that start is the last byte in the string.
// If the last codepoint is incomplete, returns the number of missing bytes via
// *missing_bytes.  If there are no leading bytes or an invalid byte is
// encountered, NULL is returned and *missing_bytes is not altered.
const char* jvp_utf8_backtrack(const char* start, const char* min, int *missing_bytes) {
  assert(min <= start);
  if (min == start) {
    return min;
  }
  int length = 0;
  int seen = 1;
  while ((length = utf8_coding_length[(unsigned char)*start]) == UTF8_CONTINUATION_BYTE) {
    if (start == min) break;
    start--;
    seen++;
  }
  if (length == 0 || length == UTF8_CONTINUATION_BYTE || length - seen < 0) {
    return NULL;
  }
  if (missing_bytes) *missing_bytes = length - seen;
  return start;
}

// If the len > 0 bytes in buf end in the middle of a codepoint, reads the rest
// of it from file.  buf must have room for 3 more bytes.  Stops at a byte that
// does not continue the codepoint, as it may be a newline or start another
// codepoint.  Returns the number of bytes added.
size_t jvp_utf8_read_rest(char* buf, size_t len, FILE* file) {
  char* end = buf + len;
  int missing = 0;
  jvp_utf8_backtrack(end - 1, buf, &missing);
  int c;
  while (missing-- > 0 && (c = getc(file)) != EOF) {
    if (utf8_coding_length[(unsigned char)c] != UTF8_CONTINUATION_BYTE) {
      ungetc(c, file);
      break;
    }
    *end++ = c;
  }
  return end - (buf + len);
}

// The rest of jvp_utf8_next(), for a first byte that is not ASCII.
const char* jvp_utf8_next_multibyte(const char* in, const char* end, int* codepoint_ret) {
  assert(in < end);
  int codepoint = -1;
  unsigned char first = (unsigned char)in[0];
  assert(first & 0x80);
  int length = utf8_coding_length[first];
  if (length == 0 || length == UTF8_CONTINUATION_BYTE) {
    /* Bad single byte - either an invalid byte or an out-of-place continuation byte */
    length = 1;
  } else if (length > end - in) {
    /* String ends before UTF8 sequence ends, so skip only its continuation bytes */
    for (length = 1; in + length < end; length++) {
      if (utf8_coding_length[(unsigned char)in[length]] != UTF8_CONTINUATION_BYTE)
        break;
    }
  } else {
    codepoint = ((unsigned)in[0]) & utf8_coding_bits[first];
    for (int i=1; i<length; i++) {
      unsigned ch = (unsigned char)in[i];
      if (utf8_coding_length[ch] != UTF8_CONTINUATION_BYTE){
        /* Invalid UTF8 sequence - not followed by the right number of continuation bytes */
        codepoint = -1;
        length = i;
        break;
      }
      codepoint = (codepoint << 6) | (ch & 0x3f);
    }
    if (codepoint < utf8_first_codepoint[length]) {
      /* Overlong UTF8 sequence */
      codepoint = -1;
    }
    if (0xD800 <= codepoint && codepoint <= 0xDFFF) {
      /* Surrogate codepoints can't be encoded in UTF8 */
      codepoint = -1;
    }
    if (codepoint > 0x10FFFF) {
      /* Outside Unicode range */
      codepoint = -1;
    }
  }
  assert(length > 0);
  *codepoint_ret = codepoint;
  return in + length;
}

#if defined(__GNUC__) || defined(__clang__)
#define JVP_NOINLINE __attribute__((noinline))
#else
#define JVP_NOINLINE
#endif

// Advance past contiguous ASCII bytes (bit 7 clear in every byte).
// 0x8080808080808080ULL tests bit 7 of all 8 byte lanes simultaneously and
// is byte-symmetric, so the test is endian-independent and alignment-safe.
static inline const char* jvp_utf8_skip_ascii(const char* in, const char* end) {
  if (end - in >= 8) {
    while (end - in >= 32) {
      uint64_t w0, w1, w2, w3;
      memcpy(&w0, in, sizeof(w0));
      memcpy(&w1, in + 8, sizeof(w1));
      memcpy(&w2, in + 16, sizeof(w2));
      memcpy(&w3, in + 24, sizeof(w3));
      if ((w0 | w1 | w2 | w3) & 0x8080808080808080ULL)
        break;
      in += 32;
    }
    while (end - in >= 8) {
      uint64_t w;
      memcpy(&w, in, sizeof(w));
      if (w & 0x8080808080808080ULL)
        break;
      in += 8;
    }
  }
  while (in < end && !(*in & 0x80))
    in++;
  return in;
}

// Cold path for strings containing non-ASCII bytes. Kept out of line so the
// ASCII fast path in jvp_utf8_is_valid() needs no address-taken codepoint
// slot or stack frame.
static JVP_NOINLINE int jvp_utf8_is_valid_multibyte(const char* in, const char* end) {
  int codepoint;
  while (in < end) {
    in = jvp_utf8_next_multibyte(in, end, &codepoint);
    if (codepoint == -1)
      return 0;
    in = jvp_utf8_skip_ascii(in, end);
  }
  return 1;
}

int jvp_utf8_is_valid(const char* in, const char* end) {
  assert(in <= end);
  in = jvp_utf8_skip_ascii(in, end);
  if (in < end)
    return jvp_utf8_is_valid_multibyte(in, end);
  return 1;
}

/* Assumes startchar is the first byte of a valid character sequence */
int jvp_utf8_decode_length(char startchar) {
	if ((startchar & 0x80) == 0) return 1;         // 0___ ____
	else if ((startchar & 0xE0) == 0xC0) return 2; // 110_ ____
	else if ((startchar & 0xF0) == 0xE0) return 3; // 1110 ____
	else return 4;                                 // 1111 ____
}

int jvp_utf8_encode_length(int codepoint) {
  if (codepoint <= 0x7F) return 1;
  else if (codepoint <= 0x7FF) return 2;
  else if (codepoint <= 0xFFFF) return 3;
  else return 4;
}

int jvp_utf8_encode(int codepoint, char* out) {
  assert(codepoint >= 0 && codepoint <= 0x10FFFF);
  char* start = out;
  if (codepoint <= 0x7F) {
    *out++ = codepoint;
  } else if (codepoint <= 0x7FF) {
    *out++ = 0xC0 + ((codepoint & 0x7C0) >> 6);
    *out++ = 0x80 + ((codepoint & 0x03F));
  } else if(codepoint <= 0xFFFF) {
    *out++ = 0xE0 + ((codepoint & 0xF000) >> 12);
    *out++ = 0x80 + ((codepoint & 0x0FC0) >> 6);
    *out++ = 0x80 + ((codepoint & 0x003F));
  } else {
    *out++ = 0xF0 + ((codepoint & 0x1C0000) >> 18);
    *out++ = 0x80 + ((codepoint & 0x03F000) >> 12);
    *out++ = 0x80 + ((codepoint & 0x000FC0) >> 6);
    *out++ = 0x80 + ((codepoint & 0x00003F));
  }
  assert(out - start == jvp_utf8_encode_length(codepoint));
  return out - start;
}

// characters with White_Space property in:
// https://www.unicode.org/Public/UCD/latest/ucd/PropList.txt
int jvp_codepoint_is_whitespace(int c) {
  return
    (c >= 0x0009 && c <= 0x000D) || // <control-0009>..<control-000D>
    c == 0x0020                  || // SPACE
    c == 0x0085                  || // <control-0085>
    c == 0x00A0                  || // NO-BREAK SPACE
    c == 0x1680                  || // OGHAM SPACE MARK
    (c >= 0x2000 && c <= 0x200A) || // EN QUAD..HAIR SPACE
    c == 0x2028                  || // LINE SEPARATOR
    c == 0x2029                  || // PARAGRAPH SEPARATOR
    c == 0x202F                  || // NARROW NO-BREAK SPACE
    c == 0x205F                  || // MEDIUM MATHEMATICAL SPACE
    c == 0x3000                     // IDEOGRAPHIC SPACE
    ;
}
