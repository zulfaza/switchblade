# Sourced by the macOS scripts. Prints the certificate for local builds, or nothing.
# A stable certificate keeps the macOS permissions of the app across rebuilds.
local_sign_id() {
  if [ -n "${SWITCHBLADE_CODESIGN_ID:-}" ]; then
    printf '%s\n' "$SWITCHBLADE_CODESIGN_ID"
    return
  fi
  security find-identity -v -p codesigning 2>/dev/null | awk -F'"' '
    /Apple Development:.*\(5NZ4Q7NXJ4\)/ { if (team == "") team = $2 }
    $2 == "Switchblade Local Dev" { local = $2 }
    /Apple Development:/ { if (personal == "") personal = $2 }
    END {
      if (team != "") print team
      else if (local != "") print local
      else if (personal != "") print personal
    }'
}
