#!/usr/bin/env bash
#
# Creates a detached PGP signatures for the SuperCollider source tarball 
# in the form 'SuperCollider-x.x.x-Source.tar.bz2.asc'.
#
# Requirements:
# - git
# - tar
# - a writable (user) /tmp folder for mktemp
# - gnupg >= 2.0.0 (if source tarball signing is requested)
# - a valid PGP signing key in the keyring (if source tarball signing is
# requested)

set -euo pipefail

get_absolute_path() {
    cd "$(dirname "$1")" && pwd -P
}

check_file_exists() {
    local target="$1"
    if [[ ! -f "${target}" ]]; then
        echo "Error: file not found: ${target}" >&2
        exit 1
    fi
}

sign_sources() {
    local output_dir
    output_dir="$(get_absolute_path "${tarball_path}")"
    gpg --detach-sign \
        -u "${signer}" \
        -o "${output_dir}/${output_name}.asc" \
        "${tarball_path}"
}

prompt_for_signing_identity() {
    if [[ -z "${signer:-}" ]]; then
        if [[ ! -t 0 ]]; then
            echo "Error: signer key is required in non-interactive mode." >&2
            exit 1
        fi

        key_ids=()
        while IFS= read -r line; do
            key_ids+=("$line")
        done < <(gpg --list-secret-keys --with-colons | awk -F: '$1 == "sec" { print $5 }')

        key_uids=()
        while IFS= read -r line; do
            key_uids+=("$line")
        done < <(
            gpg --list-secret-keys --with-colons | awk -F: '
                $1 == "sec" { if (has_key) print uid; has_key = 1; uid = ""; next }
                $1 == "uid" && has_key && uid == "" { uid = $10 }
                END { if (has_key) print uid }
            '
        )

        if [[ ${#key_ids[@]} -eq 0 ]]; then
            echo "Error: no GPG secret keys found." >&2
            exit 1
        fi

        echo "Select a signing key:"
        for i in "${!key_ids[@]}"; do
            printf "  %d) %s  %s\n" "$((i + 1))" "${key_ids[$i]}" "${key_uids[$i]:-}"
        done

        read -r -p "Enter number (or Ctrl+C to cancel): " choice
        if [[ ! "$choice" =~ ^[0-9]+$ ]] || (( choice < 1 || choice > ${#key_ids[@]} )); then
            echo "Error: invalid selection." >&2
            exit 1
        fi

        signer="${key_ids[$((choice - 1))]}"
    fi
}


print_help() {
    echo "Usage: $0 [-h] [-s <signature email or key ID>] <source_file.tar.bz2>

    Options:
    -s <signature email or key> GPG email or key ID for signing (optional)
                                If key ID is not provided, the script will
                                interactively ask to choose one from the
                                existing keys."
    exit 1
}

tarball_path=""
output_name=""
signer=""

if [[ $# -eq 0 ]]; then
    print_help
fi

while getopts ':hs:' flag; do
    case "${flag}" in
        h) print_help
           ;;
        s) signer="${OPTARG}"
           ;;
        :) echo "Error: option -${OPTARG} requires an argument." >&2
           exit 1
           ;;
        \?)
            echo "Error! Try '${0} -h'." >&2
            exit 1
            ;;
    esac
done
shift $((OPTIND - 1))

if [[ $# -lt 1 || -z "${1:-}" ]]; then
    echo "Error: need to provide a filename." >&2
    print_help
fi

if [[ $# -gt 1 ]]; then
    echo "Error: unexpected extra argument: $2" >&2
    exit 1
fi

tarball_path="$1"
check_file_exists "${tarball_path}"

output_name="$(basename "${tarball_path}")"

if [[ -z "${signer}" ]]; then
    prompt_for_signing_identity
fi

sign_sources
exit 0

# vim:set ts=4 sw=4 et:
