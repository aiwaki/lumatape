// Ordinary Vulkan WSI client for interactive Windows smoke tests. The scene
// uses only the color attachment. No postprocessing API or custom layer names.
#include <vulkan/vulkan.h>

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <cstdint>
#include <cstring>
#include <string_view>
#include <vector>

namespace {
constexpr int unavailable = 77;
constexpr wchar_t title[] = L"LumaTape Vulkan test card";

struct Options {
    unsigned seconds = 12;
    bool borderless = false, resize = false, srgb = false, probe = false, validation = false;
};

bool parse(int argc, char** argv, Options& options) {
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg(argv[i]);
        if (arg == "--borderless") options.borderless = true;
        else if (arg == "--resize") options.resize = true;
        else if (arg == "--srgb") options.srgb = true;
        else if (arg == "--probe") options.probe = true;
        else if (arg == "--validation") options.validation = true;
        else if (arg == "--seconds" && i + 1 < argc) {
            const std::string_view value(argv[++i]);
            const auto result = std::from_chars(value.data(), value.data()+value.size(), options.seconds);
            if (result.ec != std::errc{} || result.ptr != value.data()+value.size() ||
                options.seconds < 1 || options.seconds > 120) return false;
        } else return false;
    }
    return true;
}

struct Failure {
    const char* stage;
    int result;
    int code;
};
void require(bool ok, const char* stage, int code = 1) {
    if (!ok) throw Failure{stage, 0, code};
}
void check(VkResult result, const char* stage) {
    if (result == VK_SUCCESS) return;
    const bool skip = result == VK_ERROR_INCOMPATIBLE_DRIVER || result == VK_ERROR_EXTENSION_NOT_PRESENT ||
                      result == VK_ERROR_LAYER_NOT_PRESENT;
    throw Failure{stage, int(result), skip ? unavailable : 1};
}

LRESULT CALLBACK procedure(HWND window, UINT msg, WPARAM w, LPARAM l) {
    if (msg == WM_CLOSE || (msg == WM_KEYDOWN && w == VK_ESCAPE)) {
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(window, msg, w, l);
}

bool pump() {
    MSG msg{};
    while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
        if (msg.message == WM_QUIT) return false;
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return true;
}

// Observe only the central color patches of our own foreground window, once
// per second on request. The window DC can return the previous GDI backing
// store after a flip or resize. Read the displayed patch only after checking
// all four corners are still on the fixture. No bitmap is saved.
bool probe(HWND window, unsigned elapsed) {
    constexpr int width = 160, height = 16;
    RECT r{};
    if (GetForegroundWindow() != window || !IsWindowVisible(window) || IsIconic(window) ||
        !GetClientRect(window,&r) || r.right < 320 || r.bottom < 96) {
        std::printf("probe ms=%u status=skipped\n",elapsed);
        return false;
    }
    POINT pos{(r.right-width)/2,(r.bottom-height)/2};
    if (!ClientToScreen(window,&pos)) return false;
    for (int dy : {0,height-1}) for (int dx : {0,width-1}) {
        if (WindowFromPoint({pos.x+dx,pos.y+dy}) != window) {
            std::printf("probe ms=%u status=obscured\n",elapsed);
            return false;
        }
    }
    const auto dc = GetDC(nullptr);
    if (!dc) return false;
    BITMAPINFO info{};
    auto& h = info.bmiHeader;
    h.biSize = sizeof(h);
    h.biWidth = width;
    h.biHeight = -height;
    h.biPlanes = 1;
    h.biBitCount = 32;
    h.biCompression = BI_RGB;
    const auto memory = CreateCompatibleDC(dc);
    void* bits = nullptr;
    const auto bitmap = CreateDIBSection(dc,&info,DIB_RGB_COLORS,&bits,nullptr,0);
    const auto old = memory && bitmap ? SelectObject(memory,bitmap) : nullptr;
    bool read = old && BitBlt(memory,0,0,width,height,dc,pos.x,pos.y,SRCCOPY) &&
                GdiFlush() && GetForegroundWindow()==window;
    unsigned rgb[2][3]{}, delta = 0;
    if (read) {
        const auto* pixels = static_cast<const RGBQUAD*>(bits);
        for (int y=0;y<height;++y) for (int side=0;side<2;++side) {
            // Leave a 32 px guard on each side of the color transition.
            for (int x=0;x<48;++x) {
                const auto* p = pixels + y*width + side*(width-48) + x;
                rgb[side][0] += p->rgbRed;
                rgb[side][1] += p->rgbGreen;
                rgb[side][2] += p->rgbBlue;
                if (x != 0) delta += std::abs(int(p->rgbRed)-p[-1].rgbRed) +
                    std::abs(int(p->rgbGreen)-p[-1].rgbGreen) + std::abs(int(p->rgbBlue)-p[-1].rgbBlue);
            }
        }
        for (auto& side:rgb) for (unsigned& channel:side) channel /= height*48;
    }
    if (old) SelectObject(memory,old);
    if (bitmap) DeleteObject(bitmap);
    if (memory) DeleteDC(memory);
    ReleaseDC(nullptr,dc);
    const auto& a = rgb[0];
    const auto& b = rgb[1];
    // Distinguish an unavailable readback (including a black DWM surface)
    // from a genuinely clean unfiltered image with zero spatial differences.
    const bool valid = read && a[1] > a[0]+45 && a[2] > a[0]+45 && b[0] > b[1]+35 && b[1] > b[2]+20;
    std::printf("probe ms=%u status=%s grain=%.3f left=%u,%u,%u right=%u,%u,%u\n",elapsed,
                valid?"valid":"invalid",delta/(height*47*2*3.0),a[0],a[1],a[2],b[0],b[1],b[2]);
    return valid;
}

#define INSTANCE_API(X) \
    X(vkDestroyInstance) X(vkCreateWin32SurfaceKHR) X(vkDestroySurfaceKHR) \
    X(vkEnumeratePhysicalDevices) X(vkGetPhysicalDeviceProperties) X(vkGetPhysicalDeviceQueueFamilyProperties) \
    X(vkGetPhysicalDeviceSurfaceSupportKHR) X(vkGetPhysicalDeviceSurfaceFormatsKHR) \
    X(vkGetPhysicalDeviceSurfaceCapabilitiesKHR) X(vkCreateDevice) X(vkGetDeviceProcAddr)
#define DEVICE_API(X) \
    X(vkDestroyDevice) X(vkDeviceWaitIdle) X(vkGetDeviceQueue) X(vkCreateSwapchainKHR) \
    X(vkDestroySwapchainKHR) X(vkGetSwapchainImagesKHR) X(vkCreateImageView) X(vkDestroyImageView) \
    X(vkCreateRenderPass) X(vkDestroyRenderPass) X(vkCreateFramebuffer) X(vkDestroyFramebuffer) \
    X(vkCreateCommandPool) X(vkDestroyCommandPool) X(vkAllocateCommandBuffers) X(vkBeginCommandBuffer) \
    X(vkCmdBeginRenderPass) X(vkCmdClearAttachments) X(vkCmdEndRenderPass) X(vkEndCommandBuffer) \
    X(vkCreateSemaphore) X(vkDestroySemaphore) X(vkCreateFence) X(vkDestroyFence) X(vkWaitForFences) \
    X(vkResetFences) X(vkAcquireNextImageKHR) X(vkQueueSubmit) X(vkQueuePresentKHR)

struct Client {
#define DECLARE(name) PFN_##name name = nullptr;
    INSTANCE_API(DECLARE)
    DEVICE_API(DECLARE)
#undef DECLARE
    HWND hwnd = nullptr;
    HMODULE loader = nullptr;
    VkInstance instance{};
    VkSurfaceKHR surface{};
    VkPhysicalDevice gpu{};
    VkDevice device{};
    uint32_t family = 0;
    VkQueue queue{};
    VkSwapchainKHR chain{};
    VkFormat format{};
    VkExtent2D extent{};
    VkCommandPool pool{};
    VkRenderPass pass{};
    VkSemaphore acquired{};
    VkFence ready{};
    struct Buffer {
        VkImageView view{};
        VkFramebuffer fb{};
        VkCommandBuffer cmd{};
        VkSemaphore finished{};
    };
    std::vector<Buffer> images;
    unsigned presented = 0, generations = 0, probes = 0;

    void releaseChain() {
        if (!chain) return;
        if (pool) vkDestroyCommandPool(device,pool,nullptr);
        pool = {};
        for (const auto& image:images) {
            if (image.fb) vkDestroyFramebuffer(device,image.fb,nullptr);
            if (image.view) vkDestroyImageView(device,image.view,nullptr);
            if (image.finished) vkDestroySemaphore(device,image.finished,nullptr);
        }
        images.clear();
        if (pass) vkDestroyRenderPass(device,pass,nullptr);
        if (ready) vkDestroyFence(device,ready,nullptr);
        if (acquired) vkDestroySemaphore(device,acquired,nullptr);
        vkDestroySwapchainKHR(device,chain,nullptr);
        pass = {};
        ready = {};
        acquired = {};
        chain = {};
    }

    ~Client() {
        if (device && vkDestroyDevice) {
            if (vkDeviceWaitIdle) vkDeviceWaitIdle(device);
            releaseChain();
            vkDestroyDevice(device,nullptr);
        }
        if (surface) vkDestroySurfaceKHR(instance,surface,nullptr);
        if (instance && vkDestroyInstance) vkDestroyInstance(instance,nullptr);
        if (loader) FreeLibrary(loader);
        if (hwnd) DestroyWindow(hwnd);
    }

    static RECT sizeFor(bool borderless,bool small) {
        if (borderless && !small) {
            MONITORINFO m{};
            m.cbSize = sizeof(m);
            require(GetMonitorInfoW(MonitorFromPoint({0,0},MONITOR_DEFAULTTOPRIMARY),&m),"monitor");
            return m.rcMonitor;
        }
        RECT r{0,0,small?768:960,small?512:720};
        if (!borderless) require(AdjustWindowRect(&r,WS_OVERLAPPEDWINDOW,FALSE),"window size");
        return r;
    }

    void open(const Options& opt) {
        WNDCLASSW cls{};
        cls.lpfnWndProc = procedure;
        cls.hInstance = GetModuleHandleW(nullptr);
        cls.lpszClassName = L"VulkanSceneWindow";
        cls.hCursor = LoadCursorW(nullptr,IDC_ARROW);
        require(RegisterClassW(&cls)!=0,"register window");
        const auto r = sizeFor(opt.borderless,false);
        hwnd = CreateWindowW(cls.lpszClassName,title,opt.borderless?WS_POPUP:WS_OVERLAPPEDWINDOW,
            opt.borderless?r.left:CW_USEDEFAULT,opt.borderless?r.top:CW_USEDEFAULT,
            r.right-r.left,r.bottom-r.top,nullptr,nullptr,cls.hInstance,nullptr);
        require(hwnd!=nullptr,"create window");

        loader = LoadLibraryExW(L"vulkan-1.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);
        require(loader!=nullptr,"system Vulkan loader",unavailable);
        const auto get = reinterpret_cast<PFN_vkGetInstanceProcAddr>(GetProcAddress(loader,"vkGetInstanceProcAddr"));
        require(get!=nullptr,"vkGetInstanceProcAddr",unavailable);
        const auto create = reinterpret_cast<PFN_vkCreateInstance>(get(nullptr,"vkCreateInstance"));
        require(create!=nullptr,"vkCreateInstance",unavailable);
        VkApplicationInfo app{};
        app.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
        app.pApplicationName = "Vulkan test card";
        app.apiVersion = VK_API_VERSION_1_0;
        const char* extensions[] = {VK_KHR_SURFACE_EXTENSION_NAME,VK_KHR_WIN32_SURFACE_EXTENSION_NAME};
        const char* validation = "VK_LAYER_KHRONOS_validation";
        VkInstanceCreateInfo ci{};
        ci.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
        ci.pApplicationInfo = &app;
        ci.enabledExtensionCount = 2;
        ci.ppEnabledExtensionNames = extensions;
        if (opt.validation) {
            ci.enabledLayerCount = 1;
            ci.ppEnabledLayerNames = &validation;
        }
        check(create(&ci,nullptr,&instance),"vkCreateInstance");
#define GET(name) name = reinterpret_cast<PFN_##name>(get(instance,#name)); require(name!=nullptr,#name);
        INSTANCE_API(GET)
#undef GET
        VkWin32SurfaceCreateInfoKHR surfaceInfo{};
        surfaceInfo.sType = VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR;
        surfaceInfo.hwnd = hwnd;
        surfaceInfo.hinstance = cls.hInstance;
        check(vkCreateWin32SurfaceKHR(instance,&surfaceInfo,nullptr,&surface),"surface");
        selectGpu(opt.srgb);
        const float priority = 1.f;
        VkDeviceQueueCreateInfo qi{};
        qi.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
        qi.queueFamilyIndex = family;
        qi.queueCount = 1;
        qi.pQueuePriorities = &priority;
        const char* swapchain = VK_KHR_SWAPCHAIN_EXTENSION_NAME;
        VkDeviceCreateInfo di{};
        di.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
        di.queueCreateInfoCount = 1;
        di.pQueueCreateInfos = &qi;
        di.enabledExtensionCount = 1;
        di.ppEnabledExtensionNames = &swapchain;
        check(vkCreateDevice(gpu,&di,nullptr,&device),"vkCreateDevice");
#define GET(name) name = reinterpret_cast<PFN_##name>(vkGetDeviceProcAddr(device,#name)); require(name!=nullptr,#name);
        DEVICE_API(GET)
#undef GET
        vkGetDeviceQueue(device,family,0,&queue);
        ShowWindow(hwnd,SW_SHOW);
        UpdateWindow(hwnd);
        std::printf("window pid=%lu hwnd=%p borderless=%d validation=%d\n",
                    GetCurrentProcessId(),static_cast<void*>(hwnd),opt.borderless,opt.validation);
    }

    void selectGpu(bool srgb) {
        uint32_t count = 0;
        check(vkEnumeratePhysicalDevices(instance,&count,nullptr),"GPU count");
        require(count!=0,"no GPU",unavailable);
        std::vector<VkPhysicalDevice> devices(count);
        check(vkEnumeratePhysicalDevices(instance,&count,devices.data()),"GPU list");
        format = srgb?VK_FORMAT_B8G8R8A8_SRGB:VK_FORMAT_B8G8R8A8_UNORM;
        for (auto physical:devices) {
            VkPhysicalDeviceProperties props{};
            vkGetPhysicalDeviceProperties(physical,&props);
            if (props.deviceType==VK_PHYSICAL_DEVICE_TYPE_CPU) continue;
            uint32_t n=0;
            check(vkGetPhysicalDeviceSurfaceFormatsKHR(physical,surface,&n,nullptr),"format count");
            std::vector<VkSurfaceFormatKHR> formats(n);
            check(vkGetPhysicalDeviceSurfaceFormatsKHR(physical,surface,&n,formats.data()),"format list");
            if (std::none_of(formats.begin(),formats.end(),[&](const auto& f) {
                return f.colorSpace==VK_COLOR_SPACE_SRGB_NONLINEAR_KHR &&
                       (f.format==format || f.format==VK_FORMAT_UNDEFINED);
            })) continue;
            vkGetPhysicalDeviceQueueFamilyProperties(physical,&n,nullptr);
            std::vector<VkQueueFamilyProperties> families(n);
            vkGetPhysicalDeviceQueueFamilyProperties(physical,&n,families.data());
            for (uint32_t i=0;i<n;++i) {
                VkBool32 supported = VK_FALSE;
                check(vkGetPhysicalDeviceSurfaceSupportKHR(physical,i,surface,&supported),"presentation support");
                if (!supported || !(families[i].queueFlags & VK_QUEUE_GRAPHICS_BIT)) continue;
                gpu = physical;
                family = i;
                std::printf("gpu vendor=%04X device=%04X graphics_present_family=%u format=%s\n",
                            props.vendorID,props.deviceID,i,srgb?"BGRA8_SRGB":"BGRA8_UNORM");
                return;
            }
        }
        throw Failure{"No hardware graphics + present queue for format",0,unavailable};
    }

    // Record a static color chart once per swapchain image. Both UNORM and
    // sRGB targets should show the same byte values on an SDR desktop.
    void draw(const Buffer& image) {
        VkCommandBufferBeginInfo begin{};
        begin.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
        check(vkBeginCommandBuffer(image.cmd,&begin),"begin commands");
        VkClearValue black{};
        black.color.float32[3] = 1.f;
        VkRenderPassBeginInfo render{};
        render.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
        render.renderPass = pass;
        render.framebuffer = image.fb;
        render.renderArea.extent = extent;
        render.clearValueCount = 1;
        render.pClearValues = &black;
        vkCmdBeginRenderPass(image.cmd,&render,VK_SUBPASS_CONTENTS_INLINE);
        auto fill = [&](int x, int y, int endX, int endY, unsigned rgb) {
            if (endX<=x || endY<=y) return;
            VkClearAttachment color{};
            color.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
            for (int c=0;c<3;++c) {
                float v = float((rgb>>(16-c*8))&255)/255.f;
                if (format==VK_FORMAT_B8G8R8A8_SRGB) {
                    v = v<=.04045f ? v/12.92f : std::pow((v+.055f)/1.055f,2.4f);
                }
                color.clearValue.color.float32[c] = v;
            }
            color.clearValue.color.float32[3] = 1.f;
            VkClearRect area{};
            area.rect = {{x,y},{uint32_t(endX-x),uint32_t(endY-y)}};
            area.layerCount = 1;
            vkCmdClearAttachments(image.cmd,1,&color,1,&area);
        };
        const int w = int(extent.width), h = int(extent.height);
        constexpr unsigned bars[] = {0xffffff,0xffff00,0x00ffff,0x00ff00,0xff00ff,0xff0000,0x0000ff,0x000000};
        for (int i=0;i<8;++i) fill(w*i/8,0,w*(i+1)/8,h/4,bars[i]);
        for (int row=0;row<8;++row) for (int col=0;col<20;++col) {
            unsigned rgb = unsigned(34+10*col)<<16 | unsigned(215-21*row)<<8 | unsigned(221-9*col);
            fill(w*col/20,h*(4+row)/16,w*(col+1)/20-1,h*(5+row)/16-1,rgb);
        }
        fill(w/4,h*3/8,w/2,h*5/8,0x20cfc4);
        fill(w/2,h*3/8,w*3/4,h*5/8,0xee7828);
        for (int i=0;i<16;++i) {
            fill(w*i/16,h*3/4,w*(i+1)/16,h*7/8,0x111111u*i);
        }
        for (int x=0;x<w;) {
            const int step = 1<<(x*5/w);
            fill(x,h*7/8,std::min(w,x+step),h,0xffffff);
            x += step*2;
        }
        vkCmdEndRenderPass(image.cmd);
        check(vkEndCommandBuffer(image.cmd),"end commands");
    }

    void recreate(VkExtent2D want) {
        if (chain) check(vkDeviceWaitIdle(device),"wait on resize");
        VkSurfaceCapabilitiesKHR caps{};
        check(vkGetPhysicalDeviceSurfaceCapabilitiesKHR(gpu,surface,&caps),"surface capabilities");
        require((caps.supportedUsageFlags & VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT)!=0,"color attachment",unavailable);
        extent = caps.currentExtent;
        if (extent.width==UINT32_MAX) {
            extent.width = std::clamp(want.width,caps.minImageExtent.width,caps.maxImageExtent.width);
            extent.height = std::clamp(want.height,caps.minImageExtent.height,caps.maxImageExtent.height);
        }
        if (!extent.width || !extent.height) return;
        VkSwapchainCreateInfoKHR ci{};
        ci.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR;
        ci.surface = surface;
        ci.minImageCount = caps.minImageCount+1;
        if (caps.maxImageCount) ci.minImageCount = std::min(ci.minImageCount,caps.maxImageCount);
        ci.imageFormat = format;
        ci.imageColorSpace = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
        ci.imageExtent = extent;
        ci.imageArrayLayers = 1;
        ci.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
        ci.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
        ci.preTransform = caps.currentTransform;
        ci.compositeAlpha = VkCompositeAlphaFlagBitsKHR(caps.supportedCompositeAlpha & (0u-caps.supportedCompositeAlpha));
        ci.presentMode = VK_PRESENT_MODE_FIFO_KHR;
        ci.clipped = VK_TRUE;
        ci.oldSwapchain = chain;
        VkSwapchainKHR replacement{};
        check(vkCreateSwapchainKHR(device,&ci,nullptr,&replacement),"create swapchain");
        releaseChain();
        chain = replacement;

        VkAttachmentDescription color{};
        color.format = format;
        color.samples = VK_SAMPLE_COUNT_1_BIT;
        color.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
        color.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        color.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        color.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        color.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        color.finalLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
        const VkAttachmentReference ref{0,VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
        VkSubpassDescription subpass{};
        subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
        subpass.colorAttachmentCount = 1;
        subpass.pColorAttachments = &ref;
        VkSubpassDependency dependency{};
        dependency.srcSubpass = VK_SUBPASS_EXTERNAL;
        dependency.dstSubpass = 0;
        dependency.srcStageMask = dependency.dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        dependency.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
        VkRenderPassCreateInfo ri{};
        ri.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
        ri.attachmentCount = 1;
        ri.pAttachments = &color;
        ri.subpassCount = 1;
        ri.pSubpasses = &subpass;
        ri.dependencyCount = 1;
        ri.pDependencies = &dependency;
        check(vkCreateRenderPass(device,&ri,nullptr,&pass),"create render pass");

        VkCommandPoolCreateInfo pi{};
        pi.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
        pi.queueFamilyIndex = family;
        check(vkCreateCommandPool(device,&pi,nullptr,&pool),"create command pool");
        VkSemaphoreCreateInfo si{};
        si.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
        check(vkCreateSemaphore(device,&si,nullptr,&acquired),"create acquire semaphore");
        VkFenceCreateInfo fence{};
        fence.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
        fence.flags = VK_FENCE_CREATE_SIGNALED_BIT;
        check(vkCreateFence(device,&fence,nullptr,&ready),"create fence");

        uint32_t count = 0;
        check(vkGetSwapchainImagesKHR(device,chain,&count,nullptr),"image count");
        std::vector<VkImage> raw(count);
        check(vkGetSwapchainImagesKHR(device,chain,&count,raw.data()),"swapchain images");
        images.resize(count);
        for (uint32_t i=0;i<count;++i) {
            auto& image = images[i];
            VkImageViewCreateInfo vi{};
            vi.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
            vi.image = raw[i];
            vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
            vi.format = format;
            vi.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1};
            check(vkCreateImageView(device,&vi,nullptr,&image.view),"create view");
            VkFramebufferCreateInfo fi{};
            fi.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
            fi.renderPass = pass;
            fi.attachmentCount = 1;
            fi.pAttachments = &image.view;
            fi.width = extent.width;
            fi.height = extent.height;
            fi.layers = 1;
            check(vkCreateFramebuffer(device,&fi,nullptr,&image.fb),"create framebuffer");
            VkCommandBufferAllocateInfo ai{};
            ai.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
            ai.commandPool = pool;
            ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
            ai.commandBufferCount = 1;
            check(vkAllocateCommandBuffers(device,&ai,&image.cmd),"allocate commands");
            // Reuse presentation semaphores only on reacquiring the same image.
            check(vkCreateSemaphore(device,&si,nullptr,&image.finished),"create present semaphore");
            draw(image);
        }
        std::printf("swapchain generation=%u width=%u height=%u images=%u usage=color_attachment\n",
                    ++generations,extent.width,extent.height,count);
    }

    bool present() {
        check(vkWaitForFences(device,1,&ready,VK_TRUE,3000000000ull),"submit timeout");
        uint32_t index = 0;
        const auto result = vkAcquireNextImageKHR(device,chain,200000000ull,acquired,VK_NULL_HANDLE,&index);
        if (result==VK_NOT_READY || result==VK_TIMEOUT) return true;
        if (result==VK_ERROR_OUT_OF_DATE_KHR) return false;
        if (result!=VK_SUBOPTIMAL_KHR) check(result,"acquire image");
        const auto& image = images.at(index);
        const VkPipelineStageFlags stage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        VkSubmitInfo submit{};
        submit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
        submit.waitSemaphoreCount = 1;
        submit.pWaitSemaphores = &acquired;
        submit.pWaitDstStageMask = &stage;
        submit.commandBufferCount = 1;
        submit.pCommandBuffers = &image.cmd;
        submit.signalSemaphoreCount = 1;
        submit.pSignalSemaphores = &image.finished;
        check(vkResetFences(device,1,&ready),"reset submit fence");
        check(vkQueueSubmit(queue,1,&submit,ready),"submit");
        VkPresentInfoKHR info{};
        info.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
        info.waitSemaphoreCount = 1;
        info.pWaitSemaphores = &image.finished;
        info.swapchainCount = 1;
        info.pSwapchains = &chain;
        info.pImageIndices = &index;
        const auto shown = vkQueuePresentKHR(queue,&info);
        if (shown==VK_ERROR_OUT_OF_DATE_KHR) return false;
        if (shown!=VK_SUBOPTIMAL_KHR) check(shown,"present");
        ++presented;
        return true;
    }

    void run(const Options& opt) {
        open(opt);
        const auto start = GetTickCount64();
        const unsigned duration = opt.seconds*1000;
        unsigned nextProbe = 250, resized = 0, lastShown = 0;
        bool rebuild = true;
        while (pump()) {
            const unsigned elapsed = unsigned(GetTickCount64()-start);
            if (elapsed>=duration) break;
            if (opt.resize && resized<2 && elapsed>=duration*(resized+1)/3 && presented>lastShown) {
                const auto r = sizeFor(opt.borderless,resized==0);
                require(SetWindowPos(hwnd,nullptr,0,0,r.right-r.left,r.bottom-r.top,
                                     SWP_NOMOVE|SWP_NOZORDER|SWP_NOACTIVATE)!=0,"resize");
                ++resized;
                lastShown = presented;
            }
            RECT r{};
            require(GetClientRect(hwnd,&r)!=0,"client size");
            if (IsIconic(hwnd) || !r.right || !r.bottom) {
                Sleep(20);
                continue;
            }
            const VkExtent2D want{uint32_t(r.right),uint32_t(r.bottom)};
            if (rebuild || extent.width!=want.width || extent.height!=want.height) recreate(want);
            if (!chain) {
                Sleep(20);
                continue;
            }
            const auto before = presented;
            rebuild = !present();
            if (before==presented) continue;
            if (before==lastShown) {
                std::printf("presented=%u ms=%u generation=%u foreground=%d\n",
                            presented,elapsed,generations,GetForegroundWindow()==hwnd);
            }
            if (opt.probe && elapsed>=nextProbe) {
                if (probe(hwnd,elapsed)) ++probes;
                nextProbe = elapsed+1000;
            }
        }
        check(vkDeviceWaitIdle(device),"wait for completion");
        std::printf("summary presented=%u generations=%u valid_probes=%u\n",presented,generations,probes);
        require(presented>lastShown,"no presentation");
        require(!opt.resize || (resized==2 && generations>=3),"incomplete resize test");
        require(!opt.probe || probes>0,"visible color probes unavailable",unavailable);
    }
};
} // namespace

int main(int argc, char** argv) {
    std::setvbuf(stdout,nullptr,_IONBF,0);
    Options options;
    if (!parse(argc,argv,options)) {
        std::fprintf(stderr,"Usage: %s [--seconds 1..120] [--borderless] [--resize] [--srgb] [--probe] [--validation]\n",argv[0]);
        return 2;
    }
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    try {
        Client scene;
        scene.run(options);
    } catch (const Failure& error) {
        std::fprintf(stderr,"%s stage=%s result=%d\n",error.code==unavailable?"UNAVAILABLE":"FAIL",error.stage,error.result);
        return error.code;
    }
    std::puts("PASS Vulkan presentation");
    return 0;
}
