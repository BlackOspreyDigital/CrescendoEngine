cmake_minimum_required(VERSION 3.24)

# Consumer targets can share a runtime directory. Serialize only writers to
# that directory, not compilation, linking, or staging to other directories.
file(MAKE_DIRECTORY "${runtime_dir}")
file(LOCK "${runtime_dir}/.crescendo-runtime.lock" GUARD PROCESS)
file(MAKE_DIRECTORY "${runtime_dir}/conf" "${runtime_dir}/shaders")
file(COPY_FILE "${config}" "${runtime_dir}/conf/engine_settings.toml" ONLY_IF_DIFFERENT)
foreach(shader IN LISTS shaders)
    get_filename_component(name "${shader}" NAME)
    file(COPY_FILE "${shader}" "${runtime_dir}/shaders/${name}" ONLY_IF_DIFFERENT)
endforeach()
