# deps-env.sh: read by the other scripts (". tools/deps-env.sh"), not run. Finds the libraries tools/build-deps-from-source.sh built, if
# there are any: pkg-config and the wayland-scanner of that folder come first. WAYHORN_DEPS says where, if not in the usual place.
WAYHORN_DEPS=${WAYHORN_DEPS:-$HOME/.local/wayhorn-deps}
if [ -d "$WAYHORN_DEPS/lib/pkgconfig" ]; then
	case ":${PKG_CONFIG_PATH:-}:" in *":$WAYHORN_DEPS/lib/pkgconfig:"*) ;; *)
		export PKG_CONFIG_PATH="$WAYHORN_DEPS/lib/pkgconfig:$WAYHORN_DEPS/share/pkgconfig${PKG_CONFIG_PATH:+:$PKG_CONFIG_PATH}"
		export PATH="$WAYHORN_DEPS/bin:$PATH" ;; esac
fi
