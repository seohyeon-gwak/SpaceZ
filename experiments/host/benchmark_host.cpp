#include "../../src/host/host_dataset.hpp"
#include "../../src/host/host_opencl.hpp"
#include "../../src/host/host_assembly.hpp"
#include "host_bandwidth.hpp"

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <fstream>
#include <iostream>
#include <memory>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#if ZSTD_ENABLE_DICTIONARY
static std::vector<JobSpec> read_jobs(const std::string &path) {
  std::ifstream manifest(path);
  if (!manifest)
    throw std::runtime_error("Cannot open dictionary job list " + path);
  std::vector<JobSpec> jobs;
  std::string line;
  while (std::getline(manifest, line)) {
    std::istringstream row(line);
    JobSpec job;
    std::string output_directory;
    if (!std::getline(row, job.name, '\t') ||
        !std::getline(row, job.input_directory, '\t') ||
        !std::getline(row, job.dictionary_path, '\t') ||
        !std::getline(row, job.image_path, '\t') ||
        !std::getline(row, output_directory) || job.name.empty() ||
        job.input_directory.empty() || job.dictionary_path.empty() ||
        job.image_path.empty() || output_directory.empty() ||
        output_directory.find('\t') != std::string::npos)
      throw std::runtime_error("Expected five tab-separated fields in " + path);
    job.input_directory += "/";
    jobs.push_back(job);
  }
  if (jobs.empty())
    throw std::runtime_error("No dictionary jobs in " + path);
  return jobs;
}
#endif

static int verify_files(Dataset &job, host_bandwidth::Traffic &traffic) {
  size_t failed = 0;
  job.total_compressed_size = 0;
#if ZSTD_ENABLE_DICTIONARY
  traffic.add_dictionary(job.dictionary_size, fpga_zstd::KERNEL_DICTIONARY_HASH_IMAGE_BYTES);
#endif
  HostVerifier verifier(job.dictionary_bytes);
  std::vector<char> frame;
  const char *quiet_env = std::getenv("ZSTD_QUIET");
  const bool quiet = quiet_env && std::strcmp(quiet_env, "1") == 0;
  double assembly_seconds = 0, verify_seconds = 0;
  std::cout << "Stage: assembling and verifying "
            << job.file_layouts.size() << " frames in memory" << std::endl;
  const auto postprocess_start = std::chrono::steady_clock::now();
  for (const FileLayout &fl : job.file_layouts) {
    traffic.add_frame(fl.real_size);
    const auto assembly_start = std::chrono::steady_clock::now();
    assemble_frame(job, fl, frame, [&](const AssemblyPlan &plan, const uint8_t *raw) {
      traffic.add_block(plan, raw);
    });
    const auto assembly_end = std::chrono::steady_clock::now();
    const size_t compressed_size = frame.size();
    const auto verify_start = std::chrono::steady_clock::now();
    const bool verified = verify_frame(job, fl, verifier, frame);
    const auto verify_end = std::chrono::steady_clock::now();
    assembly_seconds +=
        std::chrono::duration<double>(assembly_end - assembly_start).count();
    verify_seconds +=
        std::chrono::duration<double>(verify_end - verify_start).count();
    if (!verified)
      ++failed;
    if (!quiet) {
      const double ratio =
          static_cast<double>(compressed_size) / fl.real_size * 100.0;
      std::printf("\n%s : %.2f%%   (%7u B => %7zu B)\n", fl.in_path.c_str(),
                  ratio, fl.real_size, compressed_size);
      if (verified)
        std::printf("%s : verified\n", fl.in_path.c_str());
    }
  }
  const double postprocess_seconds = std::chrono::duration<double>(
      std::chrono::steady_clock::now() - postprocess_start).count();
  std::printf("Host postprocess: %.6f s (assemble %.6f s, verify %.6f s)\n",
              postprocess_seconds, assembly_seconds, verify_seconds);
  return failed ? EXIT_FAILURE : EXIT_SUCCESS;
}

static void print_single_result(const Dataset &job, double kernel_execution_time_sec) {
  const double compression_speed_mb_per_sec =
      job.total_src_size / (1e6 * kernel_execution_time_sec);
  const double compression_ratio =
      static_cast<double>(job.total_src_size) / job.total_compressed_size;
  std::printf("FPGA kernel execution time: %.9f s\n\n",
              kernel_execution_time_sec);
  std::printf("Compression Speed: %.2f MB/s\n\n", compression_speed_mb_per_sec);

#if ZSTD_ENABLE_DICTIONARY
  const char *platform_label = "FPGA Zstd (dictionary)";
#else
  const char *platform_label = "FPGA Zstd";
#endif
  std::printf("Total input: %llu B; total .zst output: %llu B\n",
              static_cast<unsigned long long>(job.total_src_size),
              static_cast<unsigned long long>(job.total_compressed_size));
  std::printf(
      "Throughput: input MB / kernel execution seconds (1 MB = 1000000 B).\n"
      "Compression ratio: input / .zst output; shared dictionary "
      "excluded.\n\n");
  std::printf("| Platform | Throughput (MB/s) | Compression Ratio |\n"
              "| -------- | ----------------: | ----------------: |\n");
  std::printf("| %s | %.2f | %.3f× |\n\n", platform_label,
              compression_speed_mb_per_sec, compression_ratio);
}

static int execute(const std::string &xclbin, const std::vector<JobSpec> &specs,
                   bool chained) {
  cl::Context context;
  cl::CommandQueue queue;
  cl::Program program;
  std::vector<std::unique_ptr<Dataset>> jobs;
  uint64_t total_bytes = 0;
  for (const auto &spec : specs) {
    std::cout << "Input directory: " << spec.input_directory << std::endl;
    jobs.emplace_back(new Dataset(spec));
    Dataset &job = *jobs.back();
    auto files = resolve_input_files(spec.input_directory);
    const size_t file_count = files.size();
    if (job.prepare(std::move(files)) != EXIT_SUCCESS)
      throw std::runtime_error("Failed to prepare input " + spec.input_directory);
#if ZSTD_ENABLE_DICTIONARY
    std::cout << "Kernel dictionary: " << spec.image_path
              << " (format " << fpga_zstd::KERNEL_DICTIONARY_FORMAT_VERSION
              << ", DictID " << job.dictionary_id << ", content "
              << job.dictionary_size << " bytes, reps " << job.dictionary_rep1 << "/"
              << job.dictionary_rep2 << "/" << job.dictionary_rep3 << ")\n";
#endif
    std::cout << "Stage: preparing " << file_count << " input files and buffers" << std::endl;
    total_bytes += job.total_src_size;
  }

  program_device(xclbin, context, queue, program, true);
  cl_int err;
  for (const auto &job : jobs) {
    std::cout << "Stage: creating OpenCL buffers" << std::endl;
    job->bind(context, program);
    OCL_CHECK(err, err = queue.enqueueMigrateMemObjects(job->input_objects, 0));
    if (chained) {
      OCL_CHECK(err, err = queue.enqueueMigrateMemObjects(
                         job->output_objects, CL_MIGRATE_MEM_OBJECT_CONTENT_UNDEFINED));
    }
  }
  OCL_CHECK(err, err = queue.finish());

  std::vector<cl::Event> events(jobs.size());
  std::cout << "Stage: kernel execution" << std::endl;
  const auto start = std::chrono::steady_clock::now();
  for (size_t i = 0; i < jobs.size(); ++i) {
    OCL_CHECK(err, err = queue.enqueueTask(jobs[i]->compression_kernel, nullptr,
                                           &events[i]));
  }
  OCL_CHECK(err, err = queue.finish());
  const double seconds = std::chrono::duration<double>(
      std::chrono::steady_clock::now() - start).count();

  for (const auto &job : jobs) {
    OCL_CHECK(err, err = queue.enqueueMigrateMemObjects(
                       job->output_objects, CL_MIGRATE_MEM_OBJECT_HOST));
  }
  OCL_CHECK(err, err = queue.finish());

  if (chained)
    std::printf("CHAIN_PASS pass=1 datasets=%zu input_bytes=%llu wall_seconds=%.9f throughput_MBps=%.6f\n",
                jobs.size(), static_cast<unsigned long long>(total_bytes), seconds,
                total_bytes / seconds / 1e6);
  uint64_t external_bytes = 0;
  double device_seconds = 0;
  for (size_t i = 0; i < jobs.size(); ++i) {
    Dataset &job = *jobs[i];
    host_bandwidth::Traffic traffic;
    if (verify_files(job, traffic) != EXIT_SUCCESS)
      throw std::runtime_error("Frame verification failed for " + job.spec.input_directory);
    cl_ulong begin = 0, end = 0;
    OCL_CHECK(err, err = events[i].getProfilingInfo(CL_PROFILING_COMMAND_START, &begin));
    OCL_CHECK(err, err = events[i].getProfilingInfo(CL_PROFILING_COMMAND_END, &end));
    if (end <= begin)
      throw std::runtime_error("Invalid device event timestamps");
    const double elapsed = (end - begin) * 1e-9;
    device_seconds += elapsed;
    external_bytes += traffic.reads() + traffic.write_upper();
    if (chained)
      std::printf("DATASET_RESULT pass=1 dataset=%s files=%zu input_bytes=%llu compressed_bytes=%llu device_seconds=%.9f verified=1\n",
                  job.spec.name.c_str(), job.file_layouts.size(),
                  static_cast<unsigned long long>(job.total_src_size),
                  static_cast<unsigned long long>(job.total_compressed_size), elapsed);
    else
      print_single_result(job, seconds);
  }
  std::printf("EXTERNAL_MEMORY bytes=%llu device_seconds=%.9f\n",
              static_cast<unsigned long long>(external_bytes), device_seconds);
  std::cout << "DONE\n";
  return EXIT_SUCCESS;
}

int main(int argc, char **argv) {
  try {
    if (argc == 2 && std::string(argv[1]) == "--benchmark-host-version") {
      std::cout << "spacez-benchmark-host-v1\n";
      return EXIT_SUCCESS;
    }
#if ZSTD_ENABLE_DICTIONARY
    if (argc == 4 && std::string(argv[3]) == "1")
      return execute(argv[1], read_jobs(argv[2]), true);
#endif
    const JobSpec job = input_job(argc);
    return execute(argv[1], {job}, false);
  } catch (const std::exception &error) {
    std::cerr << error.what() << std::endl;
    return EXIT_FAILURE;
  }
}
