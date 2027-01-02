#include <omp.h>

enum { PAGE_BYTES = 65536, BLOCKS = 2048 };

static int verify_read(CUdeviceptr base, CUcontext ctx)
{
    int workers = omp_get_max_threads();
    if (workers > 16 || BLOCKS % workers) {
        fprintf(stderr, "Set OMP_NUM_THREADS to 1, 2, 4, 8 or 16.\n");
        return 1;
    }
    int fd = open("pattern.bin", O_RDONLY | O_DIRECT);
    if (fd < 0) {
        perror("pattern.bin");
        return 1;
    }
    CUfileDescr_t desc = {.type = CU_FILE_HANDLE_TYPE_OPAQUE_FD};
    desc.handle.fd = fd;
    CUfileHandle_t h;
    CUfileError_t e = cuFileHandleRegister(&h, &desc);
    if (e.err) {
        fprintf(stderr, "File registration failed (%d)\n", e.err);
        close(fd);
        return 1;
    }

    int registered = 0, failed = 1;
    // Separate registrations keep each DMA mapping within one GPU page.
    for (; registered < workers; registered++) {
        void *ptr = (void *)(base + registered * PAGE_BYTES);
        e = cuFileBufRegister(ptr, PAGE_BYTES, 0);
        if (e.err) {
            fprintf(stderr, "Buffer %d registration failed (%d)\n", registered, e.err);
            goto out;
        }
    }

    failed = 0;
    double start = omp_get_wtime();
    #pragma omp parallel reduction(|:failed)
    {
        int lane = omp_get_thread_num();
        CUdeviceptr ptr = base + lane * PAGE_BYTES;
        unsigned int data[PAGE_BYTES / 4];
        if (omp_get_num_threads() != workers || cuCtxSetCurrent(ctx))
            failed = 1;
        for (int i = lane; !failed && i < BLOCKS; i += workers) {
            ssize_t n = cuFileRead(h, (void *)ptr, PAGE_BYTES, (off_t)i * PAGE_BYTES, 0);
            if (n != PAGE_BYTES || cuMemcpyDtoH(data, ptr, PAGE_BYTES)) {
                fprintf(stderr, "Read or copy failed at block %d (%zd bytes)\n", i, n);
                failed = 1;
                break;
            }
            for (unsigned j = 0; j < PAGE_BYTES / 4; j++) {
                if (data[j] != (i * (PAGE_BYTES / 4) + j) * 2654435761u) {
                    fprintf(stderr, "Mismatch at block %d word %u\n", i, j);
                    failed = 1;
                    break;
                }
            }
        }
    }
    double elapsed = omp_get_wtime() - start;
out:
    while (registered)
        failed |= cuFileBufDeregister((void *)(base + --registered * PAGE_BYTES)).err != 0;
    cuFileHandleDeregister(h);
    close(fd);
    if (!failed)
        printf("verified %d bytes workers=%d %.3f GB/s including verification\n",
               BLOCKS * PAGE_BYTES, workers, BLOCKS * PAGE_BYTES / elapsed / 1e9);
    return failed;
}
