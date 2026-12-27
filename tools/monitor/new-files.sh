#!/bin/sh
# Print the name of each file that is new in a directory, as it comes.
#
#   new-files.sh DIRECTORY PATTERN [SECONDS]
#
# For a monitor of juanaco's (docs/juanaco.md). PATTERN is one of the shell's,
# '*-to-*kilo*.md', and SECONDS is how often to look, 10 unless said.
#
# What is there already is not new, but for what is newer than $JUANACO_SINCE,
# which is up to when somebody has been told: that came while nobody watched.

dir=$1 pattern=$2 every=${3:-10}

[ -n "$pattern" ] || { echo "usage: new-files.sh DIRECTORY PATTERN [SECONDS]" >&2; exit 2; }
cd "$dir" || exit 2

# In seconds: GNU's way, and then BSD's.
changed() { stat -c %Y -- "$1" 2>/dev/null || stat -f %m -- "$1" 2>/dev/null || echo 0; }

seen='
'
first=yes

while :; do
  for f in *; do
    case $f in $pattern) ;; *) continue ;; esac
    case $seen in *"
$f
"*) continue ;; esac

    seen="$seen$f
"
    if [ $first = no ] || { [ -n "$JUANACO_SINCE" ] && [ "$(changed "$f")" -gt "$JUANACO_SINCE" ]; }; then echo "$f"; fi
  done

  first=no
  sleep "$every"

  # No event, and the end of this if nobody is there to read it any more.
  echo || exit 0
done
