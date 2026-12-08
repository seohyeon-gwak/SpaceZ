#include "host_dataset.hpp"
#include "host_opencl.hpp"
#include "host_assembly.hpp"
#include "host_output.hpp"

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

static std::string grouped_count(uint64_t value) {
  std::string text = std::to_string(value);
  for (size_t i = text.size(); i > 3; i -= 3)
    text.insert(i - 3, ",");
  return text;
}

static int verify_files(Dataset &job, HostOutput *output) {
  HostVerifier verifier(job.dictionary_bytes);
  std::vector<char> frame;
  size_t failed = 0;
  job.total_compressed_size = 0;
  std::cout << (output ? "Assembling, verifying and saving frames..."
                       : "Assembling and verifying frames...") << std::endl;
  for (const auto &file : job.file_layouts) {
    assemble_frame(job, file, frame, [](const AssemblyPlan &, const uint8_t *) {});
    if (!verify_frame(job, file, verifier, frame)) {
      ++failed;
    } else if (output) {
      output->write(file.in_path.substr(job.spec.input_directory.size()),
                    frame.data(), frame.size());
    }
  }
  std::cout << "Verified " << grouped_count(job.file_layouts.size() - failed)
            << "/" << grouped_count(job.file_layouts.size()) << " files" << std::endl;
  return failed ? EXIT_FAILURE : EXIT_SUCCESS;
}

static void print_single_result(const Dataset &job, double kernel_execution_time_sec) {
  const double compression_speed_mb_per_sec =
      job.total_src_size / (1e6 * kernel_execution_time_sec);
  const double compression_ratio =
      static_cast<double>(job.total_src_size) / job.total_compressed_size;
  std::printf("\nCompression results\n"
              "  Input size         %15s B\n"
              "  Compressed size    %15s B\n"
              "  Compression ratio  %15.3f×\n"
              "  Kernel time        %15.3f ms\n"
              "  Throughput         %15.2f MB/s\n",
              grouped_count(job.total_src_size).c_str(),
              grouped_count(job.total_compressed_size).c_str(),
              compression_ratio, kernel_execution_time_sec * 1000,
              compression_speed_mb_per_sec);
}

static int execute(const std::string &xclbin, const JobSpec &spec, const char *directory) {
  std::cout << "SpaceZ\n\n"
            << "Mode        " << (ZSTD_ENABLE_DICTIONARY ? "Dictionary" : "Plain")
            << "\nInput       " << spec.input_directory << '\n';
  std::unique_ptr<HostOutput> output;
  if (directory && directory[0]) {
    output.reset(new HostOutput(spec.input_directory, directory));
    std::cout << "Output      " << directory << '\n';
  }

  cl::Context context;
  cl::CommandQueue queue;
  cl::Program program;
  Dataset job(spec);
  auto files = resolve_input_files(spec.input_directory);
  std::cout << "Preparing " << grouped_count(files.size()) << " input files..." << std::endl;
  if (job.prepare(std::move(files)) != EXIT_SUCCESS)
    throw std::runtime_error("Failed to prepare input " + spec.input_directory);
#if ZSTD_ENABLE_DICTIONARY
  std::cout << "Dictionary  " << spec.dictionary_path << " ("
            << grouped_count(job.dictionary_bytes.size()) << " B)\n";
#endif
  program_device(xclbin, context, queue, program, false);
  job.bind(context, program);
  cl_int err;
  OCL_CHECK(err, err = queue.enqueueMigrateMemObjects(job.input_objects, 0));
  OCL_CHECK(err, err = queue.finish());

  std::cout << "Running kernel..." << std::endl;
  const auto start = std::chrono::steady_clock::now();
  OCL_CHECK(err, err = queue.enqueueTask(job.compression_kernel));
  OCL_CHECK(err, err = queue.finish());
  const double seconds = std::chrono::duration<double>(
      std::chrono::steady_clock::now() - start).count();

  OCL_CHECK(err, err = queue.enqueueMigrateMemObjects(
                     job.output_objects, CL_MIGRATE_MEM_OBJECT_HOST));
  OCL_CHECK(err, err = queue.finish());
  if (verify_files(job, output.get()) != EXIT_SUCCESS)
    return EXIT_FAILURE;
  print_single_result(job, seconds);
  return EXIT_SUCCESS;
}

int main(int argc, char **argv) {
  try {
    const JobSpec job = input_job(argc);
    return execute(argv[1], job, std::getenv("ZSTD_OUTPUT_DIR"));
  } catch (const std::exception &error) {
    std::cerr << error.what() << std::endl;
    return EXIT_FAILURE;
  }
}
