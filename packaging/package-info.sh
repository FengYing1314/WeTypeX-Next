# 由本地便携包和原生包脚本共同加载，版本来源与 CMake 一致。
version=$(sed -n 's/^project([^ ]* VERSION \([^ ]*\).*/\1/p' "$project_root/CMakeLists.txt" | head -n1)
revision=$(sed -n 's/^pkgrel=//p' "$project_root/packaging/PKGBUILD.in")
native_package=$(sed -n 's/^pkgname=//p' "$project_root/packaging/PKGBUILD.in")
case "$(uname -m)" in
  x86_64|amd64) architecture=x86_64; package_arch=amd64 ;;
  aarch64|arm64) architecture=aarch64; package_arch=arm64 ;;
  *) printf 'Unsupported package architecture\n' >&2; exit 1 ;;
esac
