#include <cstdio>
#include <vector>
#include <llvm/Support/CommandLine.h>
#include <llvm/Support/ErrorHandling.h>
#include <llvm/Support/raw_ostream.h>
#include <llvm/IR/Module.h>
#include <re/adt/re_name.h>
#include <re/adt/re_re.h>
#include <kernel/core/kernel_builder.h>
#include <kernel/io/source_kernel.h>
#include <kernel/io/stdout_kernel.h>
#include <kernel/core/streamsetptr.h>
#include <kernel/scan/scanmatchgen.h>
#include <kernel/streamutils/stream_select.h>
#include <string>
#include <toolchain/toolchain.h>
#include <toolchain/toolio.h>
#include <fcntl.h>
#include <iostream>
#include <kernel/pipeline/driver/cpudriver.h>
#include <audio/audio.h>
#include <audio/stream_manipulation.h>
#include <iostream>
#include <util/aligned_allocator.h>
#include <kernel/pipeline/program_builder.h>

using namespace kernel;
using namespace llvm;
using namespace codegen;
using namespace audio;

#define SHOW_STREAM(name)           \
    if (codegen::EnableIllustrator) \
    P.captureBitstream(#name, name)
#define SHOW_BIXNUM(name)           \
    if (codegen::EnableIllustrator) \
    P.captureBixNum(#name, name)
#define SHOW_BYTES(name)            \
    if (codegen::EnableIllustrator) \
    P.captureByteData(#name, name)

static codegen::OptionCategory DemoOptions("audioamplifier Options", "");
static cl::opt<std::string> inputFile(cl::Positional, cl::desc("<input file>"), cl::cat(DemoOptions));
static cl::opt<int> amplifyFactor("factor", cl::desc("Amplification factor"), cl::Required, cl::cat(DemoOptions));
static cl::alias amplifyFactorAlias("f", cl::desc("Alias for --factor"), cl::aliasopt(amplifyFactor), cl::Hidden);
// The modified .wav file goes to the standard output, or the file of --output.
static toolio::RegisterOutputOptions OutputOptions;

typedef void (*PipelineFunctionType)(StreamSetPtr & ss_buf, int32_t fd);

PipelineFunctionType generatePipeline(CPUDriver & pxDriver, const unsigned int& amplifyFactor, const unsigned int &numChannels, const unsigned int &bitsPerSample)
{

    auto P = CreatePipeline(pxDriver, Output<streamset_t>("OutputBytes", 1, bitsPerSample * numChannels, ReturnedBuffer(1)), Input<int32_t>("inputFileDecriptor"));

    StreamSet * OutputBytes = P.getOutputStreamSet("OutputBytes");

    Scalar * const fileDescriptor = P.getInputScalar("inputFileDecriptor");

    std::vector<StreamSet *> ChannelSampleStreams(numChannels);
    for (unsigned i=0;i<numChannels;++i)
    {
        ChannelSampleStreams[i] = P.CreateStreamSet(1,bitsPerSample);
    }

    ParseAudioBuffer(P, fileDescriptor, numChannels, bitsPerSample, ChannelSampleStreams);
    
    std::vector<StreamSet *> AmplifiedSampleStreams(numChannels);

    for (unsigned i = 0; i < numChannels; ++i)
    {
        StreamSet* BasisBits = P.CreateStreamSet(bitsPerSample);
        S2P(P, bitsPerSample, ChannelSampleStreams[i], BasisBits);
        //SHOW_BIXNUM(BasisBits);
        StreamSet *AmplifiedBasisBits = P.CreateStreamSet(bitsPerSample);
        P.CreateKernelCall<AmplifyPabloKernel>(bitsPerSample, BasisBits, amplifyFactor, AmplifiedBasisBits);
        //SHOW_STREAM(AmplifiedBasisBits);

        AmplifiedSampleStreams[i] = P.CreateStreamSet(1, bitsPerSample);
        P2S(P, AmplifiedBasisBits, AmplifiedSampleStreams[i]);
        //SHOW_BYTES(OutputStreams[i]);
    }
    
    P.CreateKernelCall<MergeKernel>(bitsPerSample, AmplifiedSampleStreams[0], AmplifiedSampleStreams[1], OutputBytes);
    SHOW_BYTES(OutputBytes);
    return P.compile();
}

int main(int argc, char *argv[])
{
    codegen::ParseCommandLineOptions(argc, argv, {&DemoOptions, &toolio::InputOutputOptions, codegen::codegen_flags()});

    toolio::Input in;
    if (!toolio::openInput(inputFile, in) || !toolio::openOutput()) {
        return 1;
    }
    const int fd = in.fd;
    CPUDriver driver("demo");
    unsigned int sampleRate = 0, numChannels = 2, bitsPerSample = 8, numSamples = 0;
    bool isWav = true;
    try
    {
        readWAVHeader(fd, numChannels, sampleRate, bitsPerSample, numSamples);
        llvm::errs() << "numChannels: " << numChannels << ", sampleRate: " << sampleRate << ", bitsPerSample: " << bitsPerSample << ", numSamples: " << numSamples << "\n";
        lseek(fd, 44, SEEK_SET);
    }
    catch (const std::exception &e)
    {
        llvm::errs() << "Warning: cannot parse " << in.name << " WAV header for processing. Processing file as text.\n";
        if (lseek(fd, 0, SEEK_SET) == -1) {
            llvm::errs() << toolio::programName() << ": " << in.name << ": cannot be read again as text (a pipe)\n";
            return 1;
        }
        isWav = false;
    }

    auto fn = generatePipeline(driver, amplifyFactor, numChannels, bitsPerSample);
    StreamSetPtr wavStream;

    fn(wavStream, fd);
    toolio::closeInput(in);
    const int fd_out = toolio::outputFD();
    if (isWav) {
        auto header = createWAVHeader(numChannels, sampleRate, bitsPerSample, numSamples);
        toolio_write(fd_out, header.c_str(), header.size());
    }
    // NOTE: Despite a sample can be 8, 16, 32, etc. we treat the stream as bytestream (8-bit) to make it consistent with existing kernels.
    toolio_write(fd_out, wavStream.data<8>(), wavStream.length() * numChannels * (bitsPerSample / 8));
    return toolio::finishOutput() ? 0 : 1;
}
