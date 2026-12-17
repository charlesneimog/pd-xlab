pd_add_external(x.convolve~ x.convolve~.cpp LINK_LIBRARIES fftw3)
pd_add_external(x.pitchshift.formant~ x.pitchshift.formant~.c)
pd_add_external(x.pvoc.freeze~ x.pvoc.freeze~.c LINK_LIBRARIES fftw3f)
pd_add_external(x.vb.freeze~ x.vb.freeze~.c LINK_LIBRARIES fftw3f)
