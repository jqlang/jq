# Generate an index of the top-level definitions in src/builtin.jq, so that
# builtins_bind() parses only the definitions a program can reach.
#
# Each top-level definition starts a line with "def "; every other line must
# be blank, a comment, or indented.  For each definition this emits its byte
# range within builtin.jq, and for each name the set of definitions that it
# reaches transitively.  Dependencies are found by matching identifiers, which
# overestimates them (a name in a comment or string counts), and that is safe.
# Calls that the parser generates for syntax (.. and assignment operators) are
# matched separately; calls to C-coded builtins are resolved at runtime.
#
# Run with LC_ALL=C so that lengths are in bytes and names sort as strcmp.

function fail(msg) {
  printf "%s:%d: %s\n", FILENAME, FNR, msg > "/dev/stderr"
  failed = 1
  exit 1
}

BEGIN { ndefs = 0; nnames = 0; offset = 0; failed = 0 }

{
  line = $0
  if (substr(line, 1, 4) == "def ") {
    rest = substr(line, 5)
    if (!match(rest, /^[A-Za-z_][A-Za-z0-9_]*[(:]/))
      fail("cannot find the name of the definition")
    name = substr(rest, 1, RLENGTH - 1)
    if (ndefs > 0)
      def_len[ndefs - 1] = offset - def_off[ndefs - 1]
    def_off[ndefs] = offset
    def_name[ndefs] = name
    def_text[ndefs] = ""
    if (!(name in name_id)) {
      name_id[name] = nnames
      names[nnames++] = name
    }
    ndefs++
  } else if (line != "" && line !~ /^[ \t#]/) {
    fail("a top-level line must start with \"def \", be indented, or be a comment")
  } else if (ndefs == 0 && line !~ /^[ \t]*(#.*)?$/) {
    fail("unexpected text before the first definition")
  }
  if (ndefs > 0)
    def_text[ndefs - 1] = def_text[ndefs - 1] " " line
  offset += length(line) + 1
}

END {
  if (failed)
    exit 1
  if (ndefs == 0) {
    print "no definitions found" > "/dev/stderr"
    exit 1
  }
  def_len[ndefs - 1] = offset - def_off[ndefs - 1]

  # Direct dependencies: definitions that share a name with an identifier.
  for (i = 0; i < ndefs; i++) {
    reach[i, i] = 1
    text = def_text[i]
    while (match(text, /[A-Za-z_][A-Za-z0-9_]*/)) {
      word = substr(text, RSTART, RLENGTH)
      text = substr(text, RSTART + RLENGTH)
      if (word in name_id)
        uses[i, word] = 1
    }
    # The parser generates calls for some syntax (see parser.y).
    text = def_text[i]
    if (text ~ /\.\./)
      uses[i, "recurse"] = 1
    gsub(/[=!<>]=/, "", text)
    if (gsub(/([-|+*\/%]|\/\/)=/, "", text))
      uses[i, "_modify"] = 1
    if (text ~ /=/)
      uses[i, "_assign"] = 1
  }
  for (i = 0; i < ndefs; i++)
    for (j = 0; j < ndefs; j++)
      if ((i, def_name[j]) in uses)
        reach[i, j] = 1

  # Transitive closure (Warshall).
  for (k = 0; k < ndefs; k++)
    for (i = 0; i < ndefs; i++)
      if ((i, k) in reach)
        for (j = 0; j < ndefs; j++)
          if ((k, j) in reach)
            reach[i, j] = 1

  # Sort names for binary search (insertion sort; byte order under LC_ALL=C).
  for (i = 1; i < nnames; i++) {
    s = names[i]
    for (j = i - 1; j >= 0 && names[j] > s; j--)
      names[j + 1] = names[j]
    names[j + 1] = s
  }

  nwords = int((ndefs + 31) / 32)
  print "/* Generated from src/builtin.jq by scripts/gen_builtin_index.awk. */"
  printf "#define BUILTIN_DEFS %d\n", ndefs
  printf "#define BUILTIN_DEF_WORDS %d\n", nwords
  printf "#define BUILTIN_JQ_LENGTH %d\n", offset
  print "struct builtin_def { unsigned offset, length; };"
  print "static const struct builtin_def builtin_defs[BUILTIN_DEFS] = {"
  for (i = 0; i < ndefs; i++)
    printf "  {%d, %d}, /* %s */\n", def_off[i], def_len[i], def_name[i]
  print "};"
  print "struct builtin_name {"
  print "  const char *name;"
  print "  uint32_t reach[BUILTIN_DEF_WORDS]; /* definitions it reaches */"
  print "};"
  printf "static const struct builtin_name builtin_names[%d] = {\n", nnames
  for (n = 0; n < nnames; n++) {
    name = names[n]
    printf "  {\"%s\", {", name
    for (w = 0; w < nwords; w++) {
      v = 0
      for (b = 0; b < 32 && w * 32 + b < ndefs; b++) {
        j = w * 32 + b
        for (i = 0; i < ndefs; i++)
          if (def_name[i] == name && (i, j) in reach) {
            v += 2 ^ b
            break
          }
      }
      printf "%s%.0fu", (w ? ", " : ""), v
    }
    print "}},"
  }
  print "};"
}
