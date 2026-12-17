
/*
 LoudnessMeter.h
 
 ITU-R BS.1770.4 / EBU R128 loudness meter (header-only
 
 Signal flowo (per channel)
 
    x ---> K-weighting filter (shelf -> high-pass) ---> y
      ---> y^2 accumulated over a 100 ms SUB-BLOCK
      ---> per-channel mean square, weighted by G_c and summed over channels
      ---> energy of one sub-block: e[k]
 
 Everything else is built from the sub-block energies e[k]:
 */
