#include "gfx_vulkan/vk_compute.hpp"

#include <chrono>

#define VK_NO_PROTOTYPES
#include <vulkan/vulkan_core.h>

#include <cstdlib>
#include <cstring>
#include <dlfcn.h>

namespace playtendo::gfx {

// Em 64 bits todo handle do Vulkan e um ponteiro: guardados como uint64_t no
// cabecalho (que nao inclui o Vulkan).
template <class T> static T H(uint64_t v) { return reinterpret_cast<T>(v); }
template <class T> static uint64_t U(T h) { return reinterpret_cast<uint64_t>(h); }
// Estrutura zerada com o sType.
template <class T> static T vk_init(VkStructureType type) {
    T v{};
    v.sType = type;
    return v;
}

#define PT_VK_INSTANCE_FNS(X)                                                                                         \
    X(vkDestroyInstance) X(vkEnumeratePhysicalDevices) X(vkGetPhysicalDeviceProperties) X(vkGetPhysicalDeviceProperties2) \
    X(vkGetPhysicalDeviceFeatures2) X(vkGetPhysicalDeviceQueueFamilyProperties) X(vkGetPhysicalDeviceMemoryProperties)  \
    X(vkEnumerateDeviceExtensionProperties) X(vkCreateDevice) X(vkGetDeviceProcAddr)
#define PT_VK_DEVICE_FNS(X)                                                                                           \
    X(vkDestroyDevice) X(vkGetDeviceQueue) X(vkDeviceWaitIdle) X(vkCreateBuffer) X(vkDestroyBuffer)                    \
    X(vkGetBufferMemoryRequirements) X(vkAllocateMemory) X(vkFreeMemory) X(vkBindBufferMemory) X(vkMapMemory)          \
    X(vkGetMemoryHostPointerPropertiesEXT) X(vkCreateShaderModule) X(vkDestroyShaderModule)                          \
    X(vkCreateDescriptorSetLayout) X(vkDestroyDescriptorSetLayout) X(vkCreatePipelineLayout)                         \
    X(vkDestroyPipelineLayout) X(vkCreateComputePipelines) X(vkDestroyPipeline) X(vkCreateDescriptorPool)            \
    X(vkDestroyDescriptorPool) X(vkAllocateDescriptorSets) X(vkUpdateDescriptorSets) X(vkCreateCommandPool)          \
    X(vkDestroyCommandPool) X(vkAllocateCommandBuffers) X(vkBeginCommandBuffer) X(vkEndCommandBuffer)                \
    X(vkResetCommandBuffer) X(vkCmdBindPipeline) X(vkCmdBindDescriptorSets) X(vkCmdPushConstants) X(vkCmdDispatch)   \
    X(vkCmdPipelineBarrier) X(vkQueueSubmit) X(vkCreateFence) X(vkDestroyFence) X(vkWaitForFences) X(vkResetFences) X(vkGetFenceStatus) \
    X(vkCreateQueryPool) X(vkDestroyQueryPool) X(vkCmdResetQueryPool) X(vkCmdWriteTimestamp) X(vkGetQueryPoolResults) X(vkCmdCopyBuffer)

struct VkCompute::Fns {
#define PT_DECL(n) PFN_##n n = nullptr;
    PFN_vkGetInstanceProcAddr vkGetInstanceProcAddr = nullptr;
    PFN_vkCreateInstance vkCreateInstance = nullptr;
    PFN_vkEnumerateInstanceVersion vkEnumerateInstanceVersion = nullptr;
    PT_VK_INSTANCE_FNS(PT_DECL)
    PT_VK_DEVICE_FNS(PT_DECL)
#undef PT_DECL
};

std::unique_ptr<VkCompute> VkCompute::create(std::string* err) {
    auto fail = [&](const char* why) -> std::unique_ptr<VkCompute> {
        if (err) *err = why;
        return nullptr;
    };
    std::unique_ptr<VkCompute> c(new VkCompute);
    c->f_ = std::make_unique<Fns>();
    Fns& f = *c->f_;
    c->lib_ = dlopen("libvulkan.so.1", RTLD_NOW | RTLD_LOCAL);
    if (!c->lib_) return fail("libvulkan.so.1 nao encontrada");
    f.vkGetInstanceProcAddr = reinterpret_cast<PFN_vkGetInstanceProcAddr>(dlsym(c->lib_, "vkGetInstanceProcAddr"));
    if (!f.vkGetInstanceProcAddr) return fail("vkGetInstanceProcAddr ausente");
    f.vkCreateInstance = reinterpret_cast<PFN_vkCreateInstance>(f.vkGetInstanceProcAddr(nullptr, "vkCreateInstance"));
    f.vkEnumerateInstanceVersion =
        reinterpret_cast<PFN_vkEnumerateInstanceVersion>(f.vkGetInstanceProcAddr(nullptr, "vkEnumerateInstanceVersion"));
    uint32_t iver = VK_API_VERSION_1_0;
    if (f.vkEnumerateInstanceVersion) f.vkEnumerateInstanceVersion(&iver);
    if (!f.vkCreateInstance || iver < VK_API_VERSION_1_2) return fail("Vulkan 1.2 indisponivel");

    auto app = vk_init<VkApplicationInfo>(VK_STRUCTURE_TYPE_APPLICATION_INFO);
    app.pApplicationName = "playtendo";
    app.apiVersion = VK_API_VERSION_1_2;
    auto ici = vk_init<VkInstanceCreateInfo>(VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO);
    ici.pApplicationInfo = &app;
    VkInstance inst = VK_NULL_HANDLE;
    if (f.vkCreateInstance(&ici, nullptr, &inst) != VK_SUCCESS) return fail("vkCreateInstance falhou");
    c->instance_ = U(inst);
#define PT_LOAD_I(n) f.n = reinterpret_cast<PFN_##n>(f.vkGetInstanceProcAddr(inst, #n));
    PT_VK_INSTANCE_FNS(PT_LOAD_I)
#undef PT_LOAD_I

    uint32_t n = 0;
    f.vkEnumeratePhysicalDevices(inst, &n, nullptr);
    std::vector<VkPhysicalDevice> devs(n);
    f.vkEnumeratePhysicalDevices(inst, &n, devs.data());
    // GPU adequada: Vulkan 1.2, memoria do host importavel, 8/16 bits em
    // buffer e inteiros de 64 bits. Sem escolha explicita, a primeira dedicada.
    auto suitable = [&](VkPhysicalDevice d) {
        VkPhysicalDeviceProperties p;
        f.vkGetPhysicalDeviceProperties(d, &p);
        if (p.apiVersion < VK_API_VERSION_1_2) return false;
        uint32_t ne = 0;
        f.vkEnumerateDeviceExtensionProperties(d, nullptr, &ne, nullptr);
        std::vector<VkExtensionProperties> ext(ne);
        f.vkEnumerateDeviceExtensionProperties(d, nullptr, &ne, ext.data());
        bool host = false;
        for (const auto& e : ext) host |= std::strcmp(e.extensionName, VK_EXT_EXTERNAL_MEMORY_HOST_EXTENSION_NAME) == 0;
        auto v12 = vk_init<VkPhysicalDeviceVulkan12Features>(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES);
        auto v11 = vk_init<VkPhysicalDeviceVulkan11Features>(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES);
        v11.pNext = &v12;
        auto f2 = vk_init<VkPhysicalDeviceFeatures2>(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2);
        f2.pNext = &v11;
        f.vkGetPhysicalDeviceFeatures2(d, &f2);
        return host && v12.storageBuffer8BitAccess && v11.storageBuffer16BitAccess && f2.features.shaderInt64 &&
               f2.features.shaderInt16;
    };
    VkPhysicalDevice phys = VK_NULL_HANDLE;
    if (const char* want = std::getenv("PLAYTENDO_VK_DEVICE")) {
        const unsigned i = unsigned(std::atoi(want));
        if (i < n && suitable(devs[i])) phys = devs[i];
    } else {
        for (int pass = 0; pass < 2 && !phys; ++pass)
            for (VkPhysicalDevice d : devs) {
                VkPhysicalDeviceProperties p;
                f.vkGetPhysicalDeviceProperties(d, &p);
                if ((pass == 1 || p.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU) && suitable(d)) {
                    phys = d;
                    break;
                }
            }
    }
    if (!phys) return fail("nenhuma GPU com Vulkan 1.2, memoria do host importavel e acesso de 8/16 bits");
    c->phys_ = U(phys);
    {
        auto hp = vk_init<VkPhysicalDeviceExternalMemoryHostPropertiesEXT>(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_MEMORY_HOST_PROPERTIES_EXT);
        auto p2 = vk_init<VkPhysicalDeviceProperties2>(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2);
        p2.pNext = &hp;
        f.vkGetPhysicalDeviceProperties2(phys, &p2);
        c->name_ = p2.properties.deviceName;
        // Wave32 quando o tamanho do subgrupo e escolhivel (RDNA): o shader do
        // RDP gasta registradores demais para wave64 render bem ali.
        uint32_t ne = 0;
        f.vkEnumerateDeviceExtensionProperties(phys, nullptr, &ne, nullptr);
        std::vector<VkExtensionProperties> ext(ne);
        f.vkEnumerateDeviceExtensionProperties(phys, nullptr, &ne, ext.data());
        bool ssc = false;
        for (const auto& e : ext) ssc |= std::strcmp(e.extensionName, VK_EXT_SUBGROUP_SIZE_CONTROL_EXTENSION_NAME) == 0;
        if (ssc) {
            auto sp = vk_init<VkPhysicalDeviceSubgroupSizeControlPropertiesEXT>(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SUBGROUP_SIZE_CONTROL_PROPERTIES_EXT);
            auto q2 = vk_init<VkPhysicalDeviceProperties2>(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2);
            q2.pNext = &sp;
            f.vkGetPhysicalDeviceProperties2(phys, &q2);
            auto sf = vk_init<VkPhysicalDeviceSubgroupSizeControlFeaturesEXT>(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SUBGROUP_SIZE_CONTROL_FEATURES_EXT);
            auto g2 = vk_init<VkPhysicalDeviceFeatures2>(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2);
            g2.pNext = &sf;
            f.vkGetPhysicalDeviceFeatures2(phys, &g2);
            c->wave32_ = sf.subgroupSizeControl && sp.minSubgroupSize <= 32 && sp.maxSubgroupSize > 32 &&
                         (sp.requiredSubgroupSizeStages & VK_SHADER_STAGE_COMPUTE_BIT);
        }
        c->ts_period_ = double(p2.properties.limits.timestampPeriod);
        c->import_align_ = size_t(hp.minImportedHostPointerAlignment);
    }

    uint32_t nq = 0;
    f.vkGetPhysicalDeviceQueueFamilyProperties(phys, &nq, nullptr);
    std::vector<VkQueueFamilyProperties> qf(nq);
    f.vkGetPhysicalDeviceQueueFamilyProperties(phys, &nq, qf.data());
    // Preferencia por uma fila so de compute (sem graficos), senao qualquer uma com compute.
    int fam = -1;
    for (uint32_t i = 0; i < nq; ++i)
        if ((qf[i].queueFlags & VK_QUEUE_COMPUTE_BIT) && !(qf[i].queueFlags & VK_QUEUE_GRAPHICS_BIT)) { fam = int(i); break; }
    for (uint32_t i = 0; i < nq && fam < 0; ++i)
        if (qf[i].queueFlags & VK_QUEUE_COMPUTE_BIT) fam = int(i);
    if (fam < 0) return fail("sem fila de compute");
    c->family_ = uint32_t(fam);
    const bool ts = qf[fam].timestampValidBits != 0 && c->ts_period_ > 0;

    const float prio = 1.0f;
    auto qci = vk_init<VkDeviceQueueCreateInfo>(VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO);
    qci.queueFamilyIndex = c->family_;
    qci.queueCount = 1;
    qci.pQueuePriorities = &prio;
    auto v12 = vk_init<VkPhysicalDeviceVulkan12Features>(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES);
    v12.storageBuffer8BitAccess = VK_TRUE;
    auto v11 = vk_init<VkPhysicalDeviceVulkan11Features>(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES);
    v11.storageBuffer16BitAccess = VK_TRUE;
    v11.pNext = &v12;
    auto f2 = vk_init<VkPhysicalDeviceFeatures2>(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2);
    f2.features.shaderInt64 = VK_TRUE;
    f2.features.shaderInt16 = VK_TRUE;
    f2.pNext = &v11;
    const char* exts[] = {VK_EXT_EXTERNAL_MEMORY_HOST_EXTENSION_NAME, VK_KHR_EXTERNAL_MEMORY_EXTENSION_NAME,
                          VK_EXT_SUBGROUP_SIZE_CONTROL_EXTENSION_NAME};
    auto ssf = vk_init<VkPhysicalDeviceSubgroupSizeControlFeaturesEXT>(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SUBGROUP_SIZE_CONTROL_FEATURES_EXT);
    ssf.subgroupSizeControl = VK_TRUE;
    if (c->wave32_) {
        ssf.pNext = f2.pNext;
        f2.pNext = &ssf;
    }
    auto dci = vk_init<VkDeviceCreateInfo>(VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO);
    dci.pNext = &f2;
    dci.queueCreateInfoCount = 1;
    dci.pQueueCreateInfos = &qci;
    dci.enabledExtensionCount = c->wave32_ ? 3 : 2;
    dci.ppEnabledExtensionNames = exts;
    VkDevice dev = VK_NULL_HANDLE;
    if (f.vkCreateDevice(phys, &dci, nullptr, &dev) != VK_SUCCESS) return fail("vkCreateDevice falhou");
    c->device_ = U(dev);
#define PT_LOAD_D(n) f.n = reinterpret_cast<PFN_##n>(f.vkGetDeviceProcAddr(dev, #n));
    PT_VK_DEVICE_FNS(PT_LOAD_D)
#undef PT_LOAD_D
    VkQueue q = VK_NULL_HANDLE;
    f.vkGetDeviceQueue(dev, c->family_, 0, &q);
    c->queue_ = U(q);

    auto pci = vk_init<VkCommandPoolCreateInfo>(VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO);
    pci.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    pci.queueFamilyIndex = c->family_;
    VkCommandPool pool = VK_NULL_HANDLE;
    if (f.vkCreateCommandPool(dev, &pci, nullptr, &pool) != VK_SUCCESS) return fail("vkCreateCommandPool falhou");
    c->pool_ = U(pool);
    auto cai = vk_init<VkCommandBufferAllocateInfo>(VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO);
    cai.commandPool = pool;
    cai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    cai.commandBufferCount = 2;
    VkCommandBuffer cmd[2] = {};
    if (f.vkAllocateCommandBuffers(dev, &cai, cmd) != VK_SUCCESS) return fail("vkAllocateCommandBuffers falhou");
    for (int k = 0; k < 2; ++k) {
        c->cmd_[k] = U(cmd[k]);
        auto fci = vk_init<VkFenceCreateInfo>(VK_STRUCTURE_TYPE_FENCE_CREATE_INFO);
        VkFence fence = VK_NULL_HANDLE;
        if (f.vkCreateFence(dev, &fci, nullptr, &fence) != VK_SUCCESS) return fail("vkCreateFence falhou");
        c->fence_[k] = U(fence);
    }
    // Dois carimbos de tempo por envio (inicio e fim) em cada slot: o tempo da
    // GPU sai em gpu_seconds().
    if (ts) {
        auto qpi = vk_init<VkQueryPoolCreateInfo>(VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO);
        qpi.queryType = VK_QUERY_TYPE_TIMESTAMP;
        qpi.queryCount = 4;
        VkQueryPool qp = VK_NULL_HANDLE;
        if (f.vkCreateQueryPool(dev, &qpi, nullptr, &qp) == VK_SUCCESS) c->query_ = U(qp);
    }
    return c;
}

VkCompute::~VkCompute() {
    if (!f_) return;
    Fns& f = *f_;
    if (device_) {
        VkDevice dev = H<VkDevice>(device_);
        f.vkDeviceWaitIdle(dev);
        for (uint64_t fe : fence_)
            if (fe) f.vkDestroyFence(dev, H<VkFence>(fe), nullptr);
        if (query_) f.vkDestroyQueryPool(dev, H<VkQueryPool>(query_), nullptr);
        if (pool_) f.vkDestroyCommandPool(dev, H<VkCommandPool>(pool_), nullptr);
        f.vkDestroyDevice(dev, nullptr);
    }
    if (instance_) f.vkDestroyInstance(H<VkInstance>(instance_), nullptr);
    if (lib_) dlclose(lib_);
}

uint32_t VkCompute::memory_type(uint32_t bits, uint32_t want, uint32_t avoid) const {
    VkPhysicalDeviceMemoryProperties mp;
    f_->vkGetPhysicalDeviceMemoryProperties(H<VkPhysicalDevice>(phys_), &mp);
    for (uint32_t i = 0; i < mp.memoryTypeCount; ++i)
        if ((bits & (1u << i)) && (mp.memoryTypes[i].propertyFlags & want) == want && !(mp.memoryTypes[i].propertyFlags & avoid))
            return i;
    return ~0u;
}

bool VkCompute::import_host(void* ptr, size_t size, Buffer& out) {
    Fns& f = *f_;
    VkDevice dev = H<VkDevice>(device_);
    if ((reinterpret_cast<uintptr_t>(ptr) | size) & (import_align_ - 1)) return false;
    auto hp = vk_init<VkMemoryHostPointerPropertiesEXT>(VK_STRUCTURE_TYPE_MEMORY_HOST_POINTER_PROPERTIES_EXT);
    if (f.vkGetMemoryHostPointerPropertiesEXT(dev, VK_EXTERNAL_MEMORY_HANDLE_TYPE_HOST_ALLOCATION_BIT_EXT, ptr, &hp) != VK_SUCCESS)
        return false;
    auto ebi = vk_init<VkExternalMemoryBufferCreateInfo>(VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_BUFFER_CREATE_INFO);
    ebi.handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_HOST_ALLOCATION_BIT_EXT;
    auto bci = vk_init<VkBufferCreateInfo>(VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO);
    bci.pNext = &ebi;
    bci.size = size;
    bci.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    VkBuffer buf = VK_NULL_HANDLE;
    if (f.vkCreateBuffer(dev, &bci, nullptr, &buf) != VK_SUCCESS) return false;
    VkMemoryRequirements req;
    f.vkGetBufferMemoryRequirements(dev, buf, &req);
    const uint32_t type = memory_type(req.memoryTypeBits & hp.memoryTypeBits,
                                      VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    auto imp = vk_init<VkImportMemoryHostPointerInfoEXT>(VK_STRUCTURE_TYPE_IMPORT_MEMORY_HOST_POINTER_INFO_EXT);
    imp.handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_HOST_ALLOCATION_BIT_EXT;
    imp.pHostPointer = ptr;
    auto mai = vk_init<VkMemoryAllocateInfo>(VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO);
    mai.pNext = &imp;
    mai.allocationSize = size;
    mai.memoryTypeIndex = type;
    VkDeviceMemory mem = VK_NULL_HANDLE;
    if (type == ~0u || f.vkAllocateMemory(dev, &mai, nullptr, &mem) != VK_SUCCESS) {
        f.vkDestroyBuffer(dev, buf, nullptr);
        return false;
    }
    f.vkBindBufferMemory(dev, buf, mem, 0);
    out = Buffer{U(buf), U(mem), ptr, size};
    return true;
}

bool VkCompute::alloc_host(size_t size, Buffer& out, bool readback) {
    Fns& f = *f_;
    VkDevice dev = H<VkDevice>(device_);
    auto bci = vk_init<VkBufferCreateInfo>(VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO);
    bci.size = size;
    bci.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
    VkBuffer buf = VK_NULL_HANDLE;
    if (f.vkCreateBuffer(dev, &bci, nullptr, &buf) != VK_SUCCESS) return false;
    VkMemoryRequirements req;
    f.vkGetBufferMemoryRequirements(dev, buf, &req);
    // Entrada (a CPU so escreve, em sequencia): memoria da placa vista pela
    // BAR, que o shader le sem atravessar o PCIe. Leitura de volta pela CPU:
    // memoria do sistema cacheada, porque ler a BAR da CPU e muito lento.
    const uint32_t hv = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    uint32_t type = readback ? memory_type(req.memoryTypeBits, hv | VK_MEMORY_PROPERTY_HOST_CACHED_BIT, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)
                             : memory_type(req.memoryTypeBits, hv | VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (type == ~0u) type = memory_type(req.memoryTypeBits, hv);
    auto mai = vk_init<VkMemoryAllocateInfo>(VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO);
    mai.allocationSize = req.size;
    mai.memoryTypeIndex = type;
    VkDeviceMemory mem = VK_NULL_HANDLE;
    void* map = nullptr;
    if (type == ~0u || f.vkAllocateMemory(dev, &mai, nullptr, &mem) != VK_SUCCESS) {
        f.vkDestroyBuffer(dev, buf, nullptr);
        return false;
    }
    f.vkBindBufferMemory(dev, buf, mem, 0);
    f.vkMapMemory(dev, mem, 0, VK_WHOLE_SIZE, 0, &map);
    out = Buffer{U(buf), U(mem), map, size};
    return true;
}

bool VkCompute::alloc_device(size_t size, Buffer& out) {
    Fns& f = *f_;
    VkDevice dev = H<VkDevice>(device_);
    auto bci = vk_init<VkBufferCreateInfo>(VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO);
    bci.size = size;
    bci.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    VkBuffer buf = VK_NULL_HANDLE;
    if (f.vkCreateBuffer(dev, &bci, nullptr, &buf) != VK_SUCCESS) return false;
    VkMemoryRequirements req;
    f.vkGetBufferMemoryRequirements(dev, buf, &req);
    const uint32_t type = memory_type(req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    auto mai = vk_init<VkMemoryAllocateInfo>(VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO);
    mai.allocationSize = req.size;
    mai.memoryTypeIndex = type;
    VkDeviceMemory mem = VK_NULL_HANDLE;
    if (type == ~0u || f.vkAllocateMemory(dev, &mai, nullptr, &mem) != VK_SUCCESS) {
        f.vkDestroyBuffer(dev, buf, nullptr);
        return false;
    }
    f.vkBindBufferMemory(dev, buf, mem, 0);
    out = Buffer{U(buf), U(mem), nullptr, size};
    return true;
}

void VkCompute::copy(const Buffer& src, const Buffer& dst, const std::vector<Region>& regions) {
    if (regions.empty()) return;
    begin();
    std::vector<VkBufferCopy> r(regions.size());
    for (size_t i = 0; i < regions.size(); ++i) r[i] = VkBufferCopy{regions[i].src, regions[i].dst, regions[i].size};
    f_->vkCmdCopyBuffer(H<VkCommandBuffer>(cmd_[cur_]), H<VkBuffer>(src.buf), H<VkBuffer>(dst.buf), uint32_t(r.size()), r.data());
}

void VkCompute::barrier_transfer_compute(bool to_compute) {
    if (!recording_) return;
    auto mb = vk_init<VkMemoryBarrier>(VK_STRUCTURE_TYPE_MEMORY_BARRIER);
    VkPipelineStageFlags src, dst;
    if (to_compute) {
        mb.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        mb.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
        src = VK_PIPELINE_STAGE_TRANSFER_BIT;
        dst = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
    } else {
        mb.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
        mb.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
        src = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
        dst = VK_PIPELINE_STAGE_TRANSFER_BIT;
    }
    f_->vkCmdPipelineBarrier(H<VkCommandBuffer>(cmd_[cur_]), src, dst, 0, 1, &mb, 0, nullptr, 0, nullptr);
}

void VkCompute::release(Buffer& b) {
    VkDevice dev = H<VkDevice>(device_);
    if (b.buf) f_->vkDestroyBuffer(dev, H<VkBuffer>(b.buf), nullptr);
    if (b.mem) f_->vkFreeMemory(dev, H<VkDeviceMemory>(b.mem), nullptr);
    b = Buffer{};
}

bool VkCompute::create_pipeline(const uint32_t* spv, size_t bytes, const std::vector<const Buffer*>& buffers,
                                uint32_t push, Pipeline& out) {
    Fns& f = *f_;
    VkDevice dev = H<VkDevice>(device_);
    out = Pipeline{};
    out.buffers = uint32_t(buffers.size());
    out.push = push;
    std::vector<VkDescriptorSetLayoutBinding> binds(buffers.size());
    for (uint32_t i = 0; i < binds.size(); ++i)
        binds[i] = VkDescriptorSetLayoutBinding{i, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
    auto dli = vk_init<VkDescriptorSetLayoutCreateInfo>(VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO);
    dli.bindingCount = uint32_t(binds.size());
    dli.pBindings = binds.data();
    VkDescriptorSetLayout sl = VK_NULL_HANDLE;
    if (f.vkCreateDescriptorSetLayout(dev, &dli, nullptr, &sl) != VK_SUCCESS) return false;
    out.set_layout = U(sl);
    VkPushConstantRange pr{VK_SHADER_STAGE_COMPUTE_BIT, 0, push};
    auto pli = vk_init<VkPipelineLayoutCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO);
    pli.setLayoutCount = 1;
    pli.pSetLayouts = &sl;
    pli.pushConstantRangeCount = push ? 1 : 0;
    pli.pPushConstantRanges = &pr;
    VkPipelineLayout pl = VK_NULL_HANDLE;
    if (f.vkCreatePipelineLayout(dev, &pli, nullptr, &pl) != VK_SUCCESS) return false;
    out.layout = U(pl);
    auto smi = vk_init<VkShaderModuleCreateInfo>(VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO);
    smi.codeSize = bytes;
    smi.pCode = spv;
    VkShaderModule sm = VK_NULL_HANDLE;
    if (f.vkCreateShaderModule(dev, &smi, nullptr, &sm) != VK_SUCCESS) return false;
    auto cpi = vk_init<VkComputePipelineCreateInfo>(VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO);
    cpi.stage = vk_init<VkPipelineShaderStageCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO);
    cpi.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
    cpi.stage.module = sm;
    cpi.stage.pName = "main";
    auto rss = vk_init<VkPipelineShaderStageRequiredSubgroupSizeCreateInfoEXT>(
        VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_REQUIRED_SUBGROUP_SIZE_CREATE_INFO_EXT);
    rss.requiredSubgroupSize = 32;
    if (wave32_) cpi.stage.pNext = &rss;
    cpi.layout = pl;
    VkPipeline pipe = VK_NULL_HANDLE;
    const VkResult r = f.vkCreateComputePipelines(dev, VK_NULL_HANDLE, 1, &cpi, nullptr, &pipe);
    f.vkDestroyShaderModule(dev, sm, nullptr);
    if (r != VK_SUCCESS) return false;
    out.pipe = U(pipe);
    VkDescriptorPoolSize ps{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, uint32_t(buffers.size())};
    auto dpi = vk_init<VkDescriptorPoolCreateInfo>(VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO);
    dpi.maxSets = 1;
    dpi.poolSizeCount = 1;
    dpi.pPoolSizes = &ps;
    VkDescriptorPool dp = VK_NULL_HANDLE;
    if (f.vkCreateDescriptorPool(dev, &dpi, nullptr, &dp) != VK_SUCCESS) return false;
    out.pool = U(dp);
    auto dai = vk_init<VkDescriptorSetAllocateInfo>(VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO);
    dai.descriptorPool = dp;
    dai.descriptorSetCount = 1;
    dai.pSetLayouts = &sl;
    VkDescriptorSet ds = VK_NULL_HANDLE;
    if (f.vkAllocateDescriptorSets(dev, &dai, &ds) != VK_SUCCESS) return false;
    out.set = U(ds);
    for (uint32_t i = 0; i < buffers.size(); ++i) rebind(out, i, *buffers[i]);
    return true;
}

void VkCompute::rebind(Pipeline& p, uint32_t binding, const Buffer& b) {
    VkDescriptorBufferInfo bi{H<VkBuffer>(b.buf), 0, VK_WHOLE_SIZE};
    auto w = vk_init<VkWriteDescriptorSet>(VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET);
    w.dstSet = H<VkDescriptorSet>(p.set);
    w.dstBinding = binding;
    w.descriptorCount = 1;
    w.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    w.pBufferInfo = &bi;
    f_->vkUpdateDescriptorSets(H<VkDevice>(device_), 1, &w, 0, nullptr);
}

void VkCompute::destroy(Pipeline& p) {
    Fns& f = *f_;
    VkDevice dev = H<VkDevice>(device_);
    if (p.pool) f.vkDestroyDescriptorPool(dev, H<VkDescriptorPool>(p.pool), nullptr);
    if (p.pipe) f.vkDestroyPipeline(dev, H<VkPipeline>(p.pipe), nullptr);
    if (p.layout) f.vkDestroyPipelineLayout(dev, H<VkPipelineLayout>(p.layout), nullptr);
    if (p.set_layout) f.vkDestroyDescriptorSetLayout(dev, H<VkDescriptorSetLayout>(p.set_layout), nullptr);
    p = Pipeline{};
}

void VkCompute::begin() {
    if (recording_) return;
    wait_slot(cur_);
    VkCommandBuffer cmd = H<VkCommandBuffer>(cmd_[cur_]);
    f_->vkResetCommandBuffer(cmd, 0);
    auto bi = vk_init<VkCommandBufferBeginInfo>(VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO);
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    f_->vkBeginCommandBuffer(cmd, &bi);
    const uint32_t q = uint32_t(cur_) * 2;
    if (query_) f_->vkCmdResetQueryPool(cmd, H<VkQueryPool>(query_), q, 2);
    // O lote anterior pode ainda estar na GPU: tudo o que ele le e grava
    // (copias e shaders) acaba antes de qualquer comando deste.
    auto mb = vk_init<VkMemoryBarrier>(VK_STRUCTURE_TYPE_MEMORY_BARRIER);
    mb.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
    mb.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_READ_BIT |
                       VK_ACCESS_TRANSFER_WRITE_BIT;
    const VkPipelineStageFlags st = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT;
    f_->vkCmdPipelineBarrier(cmd, st, st, 0, 1, &mb, 0, nullptr, 0, nullptr);
    // Inicio do lote: quando tudo o que veio antes na fila acabou (com o
    // lote anterior ainda na GPU, o tempo de espera nao conta).
    if (query_) f_->vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, H<VkQueryPool>(query_), q);
    recording_ = true;
}

void VkCompute::dispatch(const Pipeline& p, const void* push, uint32_t gx, uint32_t gy, uint32_t gz) {
    begin();
    VkCommandBuffer cmd = H<VkCommandBuffer>(cmd_[cur_]);
    f_->vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, H<VkPipeline>(p.pipe));
    VkDescriptorSet ds = H<VkDescriptorSet>(p.set);
    f_->vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, H<VkPipelineLayout>(p.layout), 0, 1, &ds, 0, nullptr);
    if (p.push && push)
        f_->vkCmdPushConstants(cmd, H<VkPipelineLayout>(p.layout), VK_SHADER_STAGE_COMPUTE_BIT, 0, p.push, push);
    f_->vkCmdDispatch(cmd, gx, gy, gz);
}

void VkCompute::barrier() {
    if (!recording_) return;
    auto mb = vk_init<VkMemoryBarrier>(VK_STRUCTURE_TYPE_MEMORY_BARRIER);
    mb.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
    mb.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
    f_->vkCmdPipelineBarrier(H<VkCommandBuffer>(cmd_[cur_]), VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                             VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1, &mb, 0, nullptr, 0, nullptr);
}

void VkCompute::submit() {
    if (!recording_) return;
    VkCommandBuffer cmd = H<VkCommandBuffer>(cmd_[cur_]);
    // As escritas dos shaders e das copias ficam visiveis para o host depois da fence.
    auto mb = vk_init<VkMemoryBarrier>(VK_STRUCTURE_TYPE_MEMORY_BARRIER);
    mb.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
    mb.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
    f_->vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,
                             VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &mb, 0, nullptr, 0, nullptr);
    if (query_) f_->vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, H<VkQueryPool>(query_), uint32_t(cur_) * 2 + 1);
    f_->vkEndCommandBuffer(cmd);
    recording_ = false;
    auto si = vk_init<VkSubmitInfo>(VK_STRUCTURE_TYPE_SUBMIT_INFO);
    si.commandBufferCount = 1;
    si.pCommandBuffers = &cmd;
    f_->vkQueueSubmit(H<VkQueue>(queue_), 1, &si, H<VkFence>(fence_[cur_]));
    pending_[cur_] = true;
    if (order_[0] < 0) order_[0] = cur_;
    else order_[1] = cur_;
    cur_ ^= 1;
}

void VkCompute::wait() {
    // Do mais antigo ao mais novo (wait_slot tira o slot da ordem).
    while (order_[0] >= 0) wait_slot(order_[0]);
}

bool VkCompute::wait_slot_for(int slot, uint64_t ns) {
    if (!pending_[slot]) return true;
    if (order_[0] != slot) return false;  // o mais antigo vem antes
    VkDevice dev = H<VkDevice>(device_);
    VkFence fence = H<VkFence>(fence_[slot]);
    if (f_->vkWaitForFences(dev, 1, &fence, VK_TRUE, ns) != VK_SUCCESS) return false;
    wait_slot(slot);  // ja acabou: so a contabilidade
    return true;
}

void VkCompute::wait_slot(int slot) {
    if (!pending_[slot]) return;
    // Os lotes acabam na ordem de envio: um mais antigo que este acaba antes.
    if (order_[0] != slot && order_[0] >= 0) wait_slot(order_[0]);
    VkDevice dev = H<VkDevice>(device_);
    VkFence fence = H<VkFence>(fence_[slot]);
    // Lotes pequenos acabam em dezenas de microssegundos: consultar a fence
    // por ate 250 us sai bem mais cedo que dormir em vkWaitForFences.
    const auto t0 = std::chrono::steady_clock::now();
    while (f_->vkGetFenceStatus(dev, fence) == VK_NOT_READY &&
           std::chrono::steady_clock::now() - t0 < std::chrono::microseconds(250)) {
    }
    f_->vkWaitForFences(dev, 1, &fence, VK_TRUE, UINT64_MAX);
    f_->vkResetFences(dev, 1, &fence);
    pending_[slot] = false;
    order_[0] = order_[1];
    order_[1] = -1;
    if (query_) {
        uint64_t t[2] = {0, 0};
        if (f_->vkGetQueryPoolResults(dev, H<VkQueryPool>(query_), uint32_t(slot) * 2, 2, sizeof t, t, sizeof(uint64_t),
                                      VK_QUERY_RESULT_64_BIT) == VK_SUCCESS && t[1] > t[0])
            gpu_ns_ += double(t[1] - t[0]) * ts_period_;
    }
}

} // namespace playtendo::gfx
