# Adapt the pinned libpd for use inside another Pd process. Leave the fetched sources intact.
function(xprocess_patch_libpd_source relative_source)
    set(source "${xprocess_libpd_SOURCE_DIR}/${relative_source}")
    get_filename_component(name "${source}" NAME)
    set(patched "${CMAKE_CURRENT_BINARY_DIR}/${name}")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${source}")
    file(READ "${source}" contents)
    string(REPLACE "\r\n" "\n" contents "${contents}")
    math(EXPR last "${ARGC} - 2")
    foreach(index RANGE 1 ${last} 2)
        math(EXPR replacement "${index} + 1")
        string(FIND "${contents}" "${ARGV${index}}" match)
        if(match EQUAL -1)
            message(FATAL_ERROR "Could not apply the private libpd changes to ${relative_source}")
        endif()
        string(REPLACE "${ARGV${index}}" "${ARGV${replacement}}" contents "${contents}")
    endforeach()
    file(CONFIGURE OUTPUT "${patched}" CONTENT "${contents}" @ONLY)
    get_target_property(sources libpd_static SOURCES)
    list(REMOVE_ITEM sources "${relative_source}")
    set_property(TARGET libpd_static PROPERTY SOURCES "${sources};${patched}")
endfunction()

# Keep the host's signal disposition and skip the unused thread-local message builder.
xprocess_patch_libpd_source(
    libpd_wrapper/z_libpd.c
    [=[#ifndef __EMSCRIPTEN__
  signal(SIGFPE, SIG_IGN);
#endif
  libpd_start_message(32); // allocate array for message assembly]=]
    [=[  /* The host owns the process signal handlers. */]=])

# A host external loaded here would resolve its Pd API calls against the host.
# The normal Pd abstraction loader remains available.
xprocess_patch_libpd_source(
    pure-data/src/s_loader.c
    [=[static loader_queue_t loaders = {sys_do_load_lib, NULL};]=]
    [=[static int xprocess_skip_native_loader(t_canvas *canvas, const char *name, const char *path)
{
    (void)canvas;
    (void)name;
    (void)path;
    return 0;
}

static loader_queue_t loaders = {xprocess_skip_native_loader, NULL};]=])

xprocess_patch_libpd_source(
    pure-data/src/s_inter.c
    [=[    sys_exit(status);]=]
    [=[    pd_error(0, "x.process~: close the embedded patch with the host object's close message");]=]
    [=[    exit(status);]=]
    [=[    pd_error(0, "x.process~: close the embedded patch with the host object's close message");]=])

# Complete the pinned Pd destructor for repeatedly created libpd instances.
xprocess_patch_libpd_source(
    pure-data/src/m_class.c
    [=[    freebytes(STUFF, sizeof(*STUFF));]=]
    [=[    if (STUFF->st_soundin)
        freebytes(STUFF->st_soundin, (STUFF->st_inchannels ? STUFF->st_inchannels : 2) *
            DEFDACBLKSIZE * sizeof(t_sample));
    if (STUFF->st_soundout)
        freebytes(STUFF->st_soundout, (STUFF->st_outchannels ? STUFF->st_outchannels : 2) *
            DEFDACBLKSIZE * sizeof(t_sample));
    namelist_free(STUFF->st_externlist);
    namelist_free(STUFF->st_searchpath);
    namelist_free(STUFF->st_staticpath);
    namelist_free(STUFF->st_helppath);
    namelist_free(STUFF->st_temppath);
    freebytes(STUFF, sizeof(*STUFF));]=]
    [=[            x->pd_symhash[i] = s->s_next;]=]
    [=[            x->pd_symhash[i] = s->s_next;
            freebytes((void *)s->s_name, strlen(s->s_name)+1);]=]
    [=[                freebytes((void *)s->s_name, strlen(s->s_name)+1);
                freebytes(s, sizeof(*s));]=]
    [=[                freebytes(s, sizeof(*s));]=]
    [=[    s_inter_free(inter);  /* must happen after sys_unlock() */]=]
    [=[    s_inter_free(inter);  /* must happen after sys_unlock() */
    freebytes(x, sizeof(*x));]=])

# Free both the per-channel buffers and their owning array for inlet~ and outlet~.
xprocess_patch_libpd_source(
    pure-data/src/g_io.c
    [=[    if (x->x_rb)
        for (i = 0; i < x->x_nchans; i++)
    {
        freebytes((x->x_rb)[i].r_buf, x->x_buflength * sizeof(t_sample));
        resample_free(&(x->x_rb)[i].r_updown);
    }]=]
    [=[    if (x->x_rb)
    {
        for (i = 0; i < x->x_nchans; i++)
        {
            freebytes((x->x_rb)[i].r_buf, x->x_buflength * sizeof(t_sample));
            resample_free(&(x->x_rb)[i].r_updown);
        }
        freebytes(x->x_rb, x->x_nchans * sizeof(*x->x_rb));
    }]=])

# The final abstraction load can leave a pending argument buffer in the instance.
xprocess_patch_libpd_source(
    pure-data/src/g_canvas.c
    [=[    freebytes(THISGUI, sizeof(*THISGUI));]=]
    [=[    if (THISGUI->i_newargv)
        freebytes(THISGUI->i_newargv, THISGUI->i_newargc * sizeof(t_atom));
    freebytes(THISGUI, sizeof(*THISGUI));]=])
