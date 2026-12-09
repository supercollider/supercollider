#!/usr/bin/env bash
#
# Creates source tarballs for SuperCollider in the form of
# 'SuperCollider-x.x.x-Source.tar.bz2' and optionally detached PGP signatures
# for the created file of the form 'SuperCollider-x.x.x-Source.tar.bz2.asc'.
# If the environment variable BUILD_DIR is provided, the files will be moved to
# $BUILD_DIR/package, else to the location of this script (the repository's
# package folder).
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

validate_project_tag() {
    if ! git ls-remote -t "${upstream}"| grep -e "${version}$" > /dev/null; then
        echo "The tag '$version' could not be found in upstream repository (${upstream})."
        exit 1
    fi
}

checkout_project() {
    echo "Cloning project to ${working_dir}/${output_name}/"
    cd "$working_dir"
    git clone "$upstream" --branch "$version" \
                          --single-branch \
                          --depth=1 \
                          --recurse-submodules \
                          "${output_name}"
}

checkout_local_tag() { # copy first! it operates on the copy
    cd "${working_dir}/${output_name}"
    echo "Running 'git checkout -f $version'..." 
    git checkout -f "$version"
    echo "Updating submodules..."
    git submodule sync --recursive
    git submodule deinit --force --all
    git submodule update --init --recursive --force
}

copy_local_sources() {
    echo "Copying current source to ${working_dir}/${output_name}/"
    cp -R "$(get_absolute_path "$0")/../" "${working_dir}/${output_name}"
}

clean_sources() {
    cd "${working_dir}/${output_name}"
    echo "Removing files ignored by git..."
    git clean -ffdx
    echo "Removing other unneeded files and folders..."
    rm -rfv .git* \
            package
}

compress_sources() {
    cd "${working_dir}"
    tar -cvjSf "${output_name}.tar.bz2" "${output_name}"
}

move_sources() {
    cd "${working_dir}"
    echo "Moving source archive to ${output_dir}/"
    mv -v "${output_name}.tar.bz2" "${output_dir}/"
}

sign_sources() {
    cd "${output_dir}"
    gpg --detach-sign \
        -u "${signer}" \
        -o "${output_name}.tar.bz2.asc" \
        "${output_name}.tar.bz2"
}

cleanup_working_dir() {
    echo "Removing working directory: ${working_dir}"
    rm -rf "${working_dir}"
}

print_help() {
    echo "Usage: $0 -v <version tag> [-s <signature email or key ID>] [-l]

    Options:
    -v <version tag>            Full tag, e.g. 'Version-3.14.0' (required)
    -s <signature email or key> GPG email or key ID for signing (optional)
    -l                          Use the current source tree (optional)
                                This is an alternative to cloning the upstream repo
                                if the local tree is clean and contains the required tag.

    If the environment variable \"BUILD_DIR\" is provided, the files will be moved to
    \"\$BUILD_DIR/package\", else to the location of this script (the repository's
    package folder)."
    exit 1
}

if [ -n "${BUILD_DIR:-}" ]; then
    echo "Build dir provided: ${BUILD_DIR}"
    output_dir="${BUILD_DIR}/package"
    mkdir -p "${output_dir}"
else
    output_dir="$(get_absolute_path "$0")"
fi

upstream="https://github.com/supercollider/supercollider"
package_name="SuperCollider"
working_dir="$(mktemp -d)"
version="$(date '+%Y-%m-%d')"
output_version=""
output_name=""
signer=""
signature=0
use_local=0
previous_branch=""

# remove the working directory, no matter what
trap cleanup_working_dir EXIT

if [ ${#@} -gt 0 ]; then
    while getopts 'hlv:s:' flag; do
        case "${flag}" in
            h) print_help
                ;;
            s) signer=$OPTARG
                signature=1
                ;;
            v) version=$OPTARG
                output_version="${version//Version-}"
                ;;
            l) use_local=1
                ;;
            *)
                echo "Error! Try '${0} -h'."
                exit 1
                ;;
        esac
    done
else
    print_help
fi

output_name="${package_name}-${output_version}-Source"
if [ $use_local -eq 1 ]; then
    copy_local_sources
    checkout_local_tag
else
    validate_project_tag
    checkout_project
fi
clean_sources
compress_sources
move_sources
if [ $signature -eq 1 ]; then
    sign_sources
fi

exit 0

# vim:set ts=4 sw=4 et:
