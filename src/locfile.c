#include <assert.h>
#include <errno.h>
#include <stdarg.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include "jq.h"
#include "jv_alloc.h"
#include "locfile.h"
#include "util.h"

struct locfile* locfile_init(jq_state *jq, const char *fname, const char* data, int length) {
  struct locfile* l = jv_mem_alloc(sizeof(struct locfile));
  l->jq = jq;
  l->fname = jv_string(fname);
  l->data = jv_mem_alloc(length);
  memcpy((char*)l->data,data,length);
  l->length = length;
  l->nlines = 1;
  l->refct = 1;
  for (int i=0; i<length; i++) {
    if (data[i] == '\n') l->nlines++;
  }
  l->linemap = jv_mem_calloc(l->nlines + 1, sizeof(int));
  l->linemap[0] = 0;
  int line = 1;
  for (int i=0; i<length; i++) {
    if (data[i] == '\n') {
      l->linemap[line] = i+1;   // at start of line, not of \n
      line++;
    }
  }
  l->linemap[l->nlines] = length+1;   // virtual last \n
  return l;
}

struct locfile* locfile_retain(struct locfile* l) {
  l->refct++;
  return l;
}
void locfile_free(struct locfile* l) {
  if (--(l->refct) == 0) {
    jv_free(l->fname);
    jv_mem_free(l->linemap);
    jv_mem_free((char*)l->data);
    jv_mem_free(l);
  }
}

int locfile_get_line(struct locfile* l, int pos) {
  assert(pos < l->length);
  int line = 1;
  while (l->linemap[line] <= pos) line++;   // == if pos at start (before, never ==, because pos never on \n)
  assert(line-1 < l->nlines);
  return line-1;
}

static int locfile_line_length(struct locfile* l, int line) {
  assert(line < l->nlines);
  return l->linemap[line+1] - l->linemap[line] -1;   // -1 to omit \n
}

// Returns the source text to print in an error message, with each tab replaced by
// two spaces so that the marker below it lines up at any tab width.
static jv locfile_expand_tabs(const char* text, int length) {
  jv expanded = jv_string("");
  const char* end = text + length;
  for (const char* tab; (tab = memchr(text, '\t', end - text)) != NULL; text = tab + 1) {
    expanded = jv_string_append_buf(expanded, text, tab - text);
    expanded = jv_string_append_str(expanded, "  ");
  }
  return jv_string_append_buf(expanded, text, end - text);
}

// Returns the number of columns locfile_expand_tabs() takes to print the text,
// counting one for each multibyte character.
static int locfile_columns(const char* text, int length) {
  int columns = 0;
  for (int i = 0; i < length; i++)
    columns += text[i] == '\t' ? 2 : (text[i] & 0xC0) != 0x80;
  return columns;
}

void locfile_locate(struct locfile* l, location loc, const char* fmt, ...) {
  va_list fmtargs;
  va_start(fmtargs, fmt);

  jv m1 = jv_string_vfmt(fmt, fmtargs);
  va_end(fmtargs);
  if (!jv_is_valid(m1)) {
    jq_report_error(l->jq, m1);
    return;
  }
  if (loc.start == -1) {
    jq_report_error(l->jq, jv_string_fmt("jq: error: %s", jv_string_value(m1)));
    jv_free(m1);
    return;
  }

  int startline = locfile_get_line(l, loc.start);
  int offset = l->linemap[startline];
  int end = MIN(loc.end, MAX(l->linemap[startline+1] - 1, loc.start + 1));
  int indent = locfile_columns(l->data + offset, loc.start - offset);
  int width = MAX(locfile_columns(l->data + loc.start, end - loc.start), 1);
  jv text = locfile_expand_tabs(l->data + offset, locfile_line_length(l, startline));
  jv underline = jv_string_repeat(jv_string("^"), width);
  jv m2 = jv_string_fmt("%s at %s, line %d, column %d:\n    %s\n    %*s",
                        jv_string_value(m1), jv_string_value(l->fname),
                        startline + 1, loc.start - offset + 1,
                        jv_string_value(text),
                        indent + width, jv_string_value(underline));
  jv_free(m1);
  jv_free(text);
  jv_free(underline);
  jq_report_error(l->jq, m2);
  return;
}
