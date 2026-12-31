#ifndef LOADMAPSELFTEST_H
#define LOADMAPSELFTEST_H

#ifdef MAPGEN_SELFTEST
//--selftest: the helpers the guards stand on, on tiny worlds built by hand
bool mapGeneratorSelfTest();
//--fuzz <count> [first seed]: whole generations with random settings, every guard of the
//generator on. Each one runs in its own folder, fuzz/<slot>/ next to the binary.
bool mapGeneratorFuzz(const unsigned int count,const unsigned int firstSeed);
#endif

#endif
