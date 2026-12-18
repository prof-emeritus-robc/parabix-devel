#  Part of the Parabix Project, under the Open Software License 3.0.
#  SPDX-License-Identifier: OSL-3.0

# module: re.abnf

parabix_add_module(
NAME
    re.abnf
SRC
    abnf_analysis.cpp
    abnf_parser.cpp
    abnf_registry.cpp
DEPS
    re.adt
    toolchain
)

#  The ABNF grammars of the source tree (third_party/ietf-abnf, imported from
#  the RFCs by scripts/ABNF/import_abnf.py): the default grammar directory
#  (defaultGrammarDirectory).  Installed with the runtime as
#  <datadir>/parabix/abnf (cmake/ParabixInstall.cmake), where the tools find it
#  relative to their own location; the build tree has a link in its place
#  (<build>/share/parabix/abnf), so that the tools of a build tree read the
#  source tree's grammars, not those of an installation.
target_compile_definitions(re.abnf PRIVATE
    PARABIX_SOURCE_ABNF_DIR="${PROJECT_SOURCE_DIR}/third_party/ietf-abnf")
file(MAKE_DIRECTORY ${PARABIX_BUILD_DATADIR})
file(CREATE_LINK ${PROJECT_SOURCE_DIR}/third_party/ietf-abnf ${PARABIX_BUILD_DATADIR}/abnf SYMBOLIC)
