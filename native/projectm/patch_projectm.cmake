# UI-11: patch libprojectM 4.1.x so a frame's final image goes to the framebuffer that is bound when the frame starts
# (our off-screen framebuffer) instead of always framebuffer 0. projectM's development branch does the same with a
# new projectm_opengl_render_frame_fbo(); once a release has it, drop this patch and call that instead.
#
# Run by FetchContent's PATCH_COMMAND: cmake -DSOURCE_DIR=<projectM source> -P patch_projectm.cmake
# The change is published with AudioTastic's sources (LGPL-2.1 section 2: modified library sources must be available).
set(file "${SOURCE_DIR}/src/libprojectM/ProjectM.cpp")
file(READ "${file}" text)
if(text MATCHES "at_targetFramebuffer")
  return() # already patched
endif()

# (No ';' in the pattern: CMake would split each match into two list items at it.)
string(REGEX MATCHALL "glBindFramebuffer\\(GL_DRAW_FRAMEBUFFER, 0\\)" binds "${text}")
list(LENGTH binds count)
string(REGEX MATCHALL "void ProjectM::RenderFrame\\(\\)[\r\n]+\\{" starts "${text}")
list(LENGTH starts start_count)
if(NOT count EQUAL 1 OR NOT start_count EQUAL 1)
  message(FATAL_ERROR "patch_projectm.cmake: ProjectM.cpp changed (found ${count} bind(s) of framebuffer 0 and "
                      "${start_count} RenderFrame()); update the patch for this projectM version")
endif()

string(REGEX REPLACE "(void ProjectM::RenderFrame\\(\\)[\r\n]+\\{)"
  "\\1\n    // AudioTastic patch: remember the caller's framebuffer.\n    GLint at_targetFramebuffer = 0;\n    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &at_targetFramebuffer);\n"
  text "${text}")
string(REPLACE "glBindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);"
  "glBindFramebuffer(GL_DRAW_FRAMEBUFFER, static_cast<GLuint>(at_targetFramebuffer)); // AudioTastic patch"
  text "${text}")
file(WRITE "${file}" "${text}")
message(STATUS "Patched ${file}: the final image goes to the caller's framebuffer")
