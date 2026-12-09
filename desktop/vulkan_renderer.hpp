#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <unordered_map>
#include <vector>

#define GLFW_INCLUDE_VULKAN
#include <GLFW/glfw3.h>
#include <imgui.h>

#include "math_gl.hpp"
#include "terrain_surface.hpp"

namespace astro_ui {

struct SkyPlateVertex {
    float x, y, z;
    float u, v;
    float r, g, b, a;
};

struct BasicUbo {
    float view[16];
    float proj[16];
    std::int32_t proj_mode;
    float stereo_scale;
    float aspect;
    float pad0;
};

struct SkyScatterUbo {
    float inv_rot_c0[4];
    float inv_rot_c1[4];
    float inv_rot_c2[4];
    float sun_dir[4];   // xyz + sun_alt_deg in w
    float moon_dir[4];  // xyz + moon_alt_deg in w
    float base_sky[4];  // rgb + moon_illum in w
    std::int32_t proj_mode;
    float stereo_scale;
    float tan_half_fov;
    float aspect;
};

struct MoonDiscUbo {
    float inv_rot_c0[4];
    float inv_rot_c1[4];
    float inv_rot_c2[4];
    float moon_dir[4];  // xyz + angular_radius_rad in w
    float sun_dir[4];   // xyz + moon_illum in w
    std::int32_t proj_mode;
    float stereo_scale;
    float tan_half_fov;
    float aspect;
    float alpha_scale;
    float pad[3];
};

struct CloudUbo {
    float inv_rot_c0[4];
    float inv_rot_c1[4];
    float inv_rot_c2[4];
    float light_dir[4];    // xyz + time_sec in w
    float cloud_params[4]; // low, mid, high, sun_alt_deg
    float moon_params[4];  // moon_alt_deg, moon_illum, stereo_scale, tan_half_fov
    std::int32_t proj_mode;
    float aspect;
    float pad[2];
};

struct CubemapBlitUbo {
    float inv_rot_c0[4];
    float inv_rot_c1[4];
    float inv_rot_c2[4];
    float stereo_scale;
    float aspect;
    float pad[2];
};

struct TerrainPushConstants {
    float view[16];
    std::int32_t shade_mode;
    std::int32_t pad[3];
};

struct TerrainUbo {
    float proj[16];
    float sky_color[4];      // rgb + min_elev in w
    float sun_dir[4];        // xyz + sun_alt_deg in w
    float moon_dir[4];       // xyz + moon_alt_deg in w
    float surf_bounds_xz[4]; // min_x, max_x, min_z, max_z
    float scalars[4];        // max_elev, stereo_scale, aspect, moon_illum
    std::int32_t flags0[4];  // proj_mode, enable_fog, building_lights, street_lights
    std::int32_t flags1[4];  // layer_veg, layer_roads, layer_water, layer_bldg
    std::int32_t flags2[4];  // sea_level, contours, has_surface, pad
};

class VulkanRenderer {
public:
    static constexpr int kMaxFramesInFlight = 2;
    static constexpr int kCubeSize = 2048;

    VulkanRenderer() = default;
    ~VulkanRenderer();

    VulkanRenderer(const VulkanRenderer&) = delete;
    VulkanRenderer& operator=(const VulkanRenderer&) = delete;

    bool init(GLFWwindow* window);
    void shutdown();

    void notify_framebuffer_resized();

    void upload_terrain_mesh(const TerrainMesh& mesh);
    void upload_tree_vertices(const std::vector<TerrainVertex>& verts);
    void upload_building_vertices(const std::vector<TerrainVertex>& verts);
    void upload_pole_vertices(const std::vector<TerrainVertex>& verts);
    void upload_surface_texture(const SurfaceLayer& surf);

    bool begin_frame(int fb_w, int fb_h);
    void render_terrain_cubemap_passes(
        const TerrainUbo& ubo,
        int base_shade_mode,
        const Mat4 cube_views[6],
        bool wireframe,
        bool draw_trees,
        bool draw_buildings,
        bool draw_poles);
    void begin_main_render_pass(float clear_r, float clear_g, float clear_b);

    void draw_sky_scatter(const SkyScatterUbo& ubo);
    void draw_moon_disc(const MoonDiscUbo& ubo);
    void draw_cloud_mask(const CloudUbo& ubo);
    void draw_cubemap_blit(const CubemapBlitUbo& ubo);
    void draw_basic_lines(const BasicUbo& ubo, const VertexPosColor* verts, std::size_t count);
    void draw_basic_line_strip(const BasicUbo& ubo, const VertexPosColor* verts, std::size_t count);
    void draw_basic_triangle_strip(const BasicUbo& ubo, const VertexPosColor* verts, std::size_t count);
    void draw_basic_points(const BasicUbo& ubo, const VertexPosColor* verts, std::size_t count);

    // 天球影像貼圖與 HiPS/DSS 圖磚介面
    uint64_t upload_sky_texture(int w, int h, const std::uint8_t* rgba, bool clamp_edge = true);
    void destroy_sky_texture(uint64_t tex_id);
    void draw_sky_plate_mesh(
        const BasicUbo& ubo,
        uint64_t tex_id,
        const SkyPlateVertex* verts,
        std::size_t count,
        bool additive = true);
    void draw_terrain_main(
        const TerrainUbo& ubo,
        const Mat4& view,
        int base_shade_mode,
        bool wireframe,
        bool draw_trees,
        bool draw_buildings,
        bool draw_poles);

    void draw_imgui(ImDrawData* draw_data);
    void end_frame_and_present();

    bool supports_wireframe() const { return wireframe_supported_; }
    const char* device_name() const { return device_name_; }

private:
    struct BufferAlloc {
        VkBuffer buffer = VK_NULL_HANDLE;
        VkDeviceMemory memory = VK_NULL_HANDLE;
        void* mapped = nullptr;
        VkDeviceSize size = 0;
    };

    struct FrameData {
        VkCommandPool cmd_pool = VK_NULL_HANDLE;
        VkCommandBuffer cmd = VK_NULL_HANDLE;
        VkSemaphore image_available = VK_NULL_HANDLE;
        VkSemaphore render_finished = VK_NULL_HANDLE;
        VkFence in_flight = VK_NULL_HANDLE;

        BufferAlloc dyn_vbo{};
        VkDeviceSize dyn_vbo_offset = 0;

        BufferAlloc ubo_ring{};
        VkDeviceSize ubo_ring_offset = 0;

        VkDescriptorSet ubo_set = VK_NULL_HANDLE;
    };

    bool create_instance();
    bool select_physical_device();
    bool create_device();
    bool create_swapchain(int fb_w, int fb_h);
    void destroy_swapchain();
    bool recreate_swapchain();
    bool create_render_passes();
    bool create_swapchain_framebuffers();
    bool create_cubemap_resources();
    bool create_descriptor_resources();
    bool create_pipelines();
    bool create_frame_resources();
    bool create_static_quad();
    bool create_dummy_surface_texture();
    bool init_imgui();

    uint32_t find_memory_type(uint32_t type_filter, VkMemoryPropertyFlags props) const;
    bool create_buffer(
        VkDeviceSize size,
        VkBufferUsageFlags usage,
        VkMemoryPropertyFlags props,
        BufferAlloc& out,
        bool map_memory = false);
    void destroy_buffer(BufferAlloc& buf);
    bool upload_static_buffer(
        const void* data,
        VkDeviceSize size,
        VkBufferUsageFlags usage,
        BufferAlloc& out);

    VkCommandBuffer begin_single_time_commands();
    void end_single_time_commands(VkCommandBuffer cmd);

    void transition_image_layout(
        VkCommandBuffer cmd,
        VkImage image,
        VkImageLayout old_layout,
        VkImageLayout new_layout,
        uint32_t layer_count,
        VkImageAspectFlags aspect_mask);

    VkShaderModule compile_glsl_to_module(const char* glsl_src, int shader_kind, const char* debug_name);

    uint32_t alloc_ubo_slice(const void* data, std::size_t size);
    bool alloc_dyn_vertices(const VertexPosColor* verts, std::size_t count, VkDeviceSize& out_offset);
    void draw_basic_internal(
        VkPipeline pipeline,
        const BasicUbo& ubo,
        const VertexPosColor* verts,
        std::size_t count);

    GLFWwindow* window_ = nullptr;
    VkInstance instance_ = VK_NULL_HANDLE;
    VkSurfaceKHR surface_ = VK_NULL_HANDLE;
    VkPhysicalDevice physical_device_ = VK_NULL_HANDLE;
    VkDevice device_ = VK_NULL_HANDLE;
    uint32_t graphics_family_ = 0;
    uint32_t present_family_ = 0;
    VkQueue graphics_queue_ = VK_NULL_HANDLE;
    VkQueue present_queue_ = VK_NULL_HANDLE;
    VkPhysicalDeviceProperties device_props_{};
    char device_name_[256] = "Vulkan GPU";
    bool wireframe_supported_ = false;
    bool clip_distance_supported_ = false;
    bool sample_shading_supported_ = false;
    bool anisotropy_supported_ = false;

    VkSwapchainKHR swapchain_ = VK_NULL_HANDLE;
    VkFormat swapchain_format_ = VK_FORMAT_B8G8R8A8_UNORM;
    VkFormat depth_format_ = VK_FORMAT_D32_SFLOAT;
    VkSampleCountFlagBits msaa_samples_ = VK_SAMPLE_COUNT_1_BIT;
    VkExtent2D swapchain_extent_{};
    std::vector<VkImage> swapchain_images_;
    std::vector<VkImageView> swapchain_views_;
    VkImage msaa_color_image_ = VK_NULL_HANDLE;
    VkDeviceMemory msaa_color_memory_ = VK_NULL_HANDLE;
    VkImageView msaa_color_view_ = VK_NULL_HANDLE;
    VkImage depth_image_ = VK_NULL_HANDLE;
    VkDeviceMemory depth_memory_ = VK_NULL_HANDLE;
    VkImageView depth_view_ = VK_NULL_HANDLE;
    std::vector<VkFramebuffer> swapchain_framebuffers_;
    bool framebuffer_resized_ = false;

    VkRenderPass main_render_pass_ = VK_NULL_HANDLE;
    VkRenderPass cube_render_pass_ = VK_NULL_HANDLE;

    // Cubemap offscreen targets
    VkImage cube_color_image_ = VK_NULL_HANDLE;
    VkDeviceMemory cube_color_memory_ = VK_NULL_HANDLE;
    VkImageView cube_sample_view_ = VK_NULL_HANDLE;
    std::array<VkImageView, 6> cube_face_views_{};
    VkImage cube_depth_image_ = VK_NULL_HANDLE;
    VkDeviceMemory cube_depth_memory_ = VK_NULL_HANDLE;
    VkImageView cube_depth_view_ = VK_NULL_HANDLE;
    std::array<VkFramebuffer, 6> cube_framebuffers_{};
    VkSampler linear_sampler_ = VK_NULL_HANDLE;
    VkSampler nearest_sampler_ = VK_NULL_HANDLE;

    // Surface texture
    VkImage surface_image_ = VK_NULL_HANDLE;
    VkDeviceMemory surface_memory_ = VK_NULL_HANDLE;
    VkImageView surface_view_ = VK_NULL_HANDLE;
    std::uint64_t uploaded_surface_gen_ = 0;

    // Descriptors
    VkDescriptorPool descriptor_pool_ = VK_NULL_HANDLE;
    VkDescriptorPool sky_tex_pool_ = VK_NULL_HANDLE;
    VkDescriptorPool imgui_pool_ = VK_NULL_HANDLE;
    VkDescriptorSetLayout ubo_set_layout_ = VK_NULL_HANDLE;
    VkDescriptorSetLayout tex_set_layout_ = VK_NULL_HANDLE;
    VkDescriptorSetLayout sky_tex_set_layout_ = VK_NULL_HANDLE;
    VkDescriptorSet tex_set_ = VK_NULL_HANDLE;

    // Pipeline layouts & pipelines
    VkPipelineLayout basic_layout_ = VK_NULL_HANDLE;
    VkPipelineLayout fullscreen_layout_ = VK_NULL_HANDLE;
    VkPipelineLayout terrain_layout_ = VK_NULL_HANDLE;
    VkPipelineLayout sky_plate_layout_ = VK_NULL_HANDLE;

    VkPipeline sky_scatter_pipeline_ = VK_NULL_HANDLE;
    VkPipeline moon_disc_pipeline_ = VK_NULL_HANDLE;
    VkPipeline cloud_pipeline_ = VK_NULL_HANDLE;
    VkPipeline cubemap_blit_pipeline_ = VK_NULL_HANDLE;
    VkPipeline basic_lines_pipeline_ = VK_NULL_HANDLE;
    VkPipeline basic_line_strip_pipeline_ = VK_NULL_HANDLE;
    VkPipeline basic_tri_strip_pipeline_ = VK_NULL_HANDLE;
    VkPipeline basic_points_pipeline_ = VK_NULL_HANDLE;
    VkPipeline sky_plate_add_pipeline_ = VK_NULL_HANDLE;
    VkPipeline sky_plate_alpha_pipeline_ = VK_NULL_HANDLE;

    struct SkyTexAlloc {
        VkImage image = VK_NULL_HANDLE;
        VkDeviceMemory memory = VK_NULL_HANDLE;
        VkImageView view = VK_NULL_HANDLE;
        VkDescriptorSet set = VK_NULL_HANDLE;
        uint64_t destroy_after_frame = 0;
    };
    uint64_t next_sky_tex_id_ = 1;
    uint64_t frame_serial_ = 0;
    std::unordered_map<uint64_t, SkyTexAlloc> sky_textures_;
    std::vector<SkyTexAlloc> pending_destroy_sky_textures_;
    VkPipeline terrain_main_pipeline_ = VK_NULL_HANDLE;
    VkPipeline terrain_wire_pipeline_ = VK_NULL_HANDLE;
    VkPipeline terrain_cube_pipeline_ = VK_NULL_HANDLE;
    VkPipeline terrain_cube_wire_pipeline_ = VK_NULL_HANDLE;

    // Static & Terrain geometry buffers
    BufferAlloc quad_vbo_{};
    BufferAlloc terrain_vbo_{};
    BufferAlloc terrain_ebo_{};
    uint32_t terrain_index_count_ = 0;
    BufferAlloc tree_vbo_{};
    uint32_t tree_vert_count_ = 0;
    BufferAlloc building_vbo_{};
    uint32_t building_vert_count_ = 0;
    BufferAlloc pole_vbo_{};
    uint32_t pole_vert_count_ = 0;

    // Frames in flight
    VkCommandPool upload_cmd_pool_ = VK_NULL_HANDLE;
    std::array<FrameData, kMaxFramesInFlight> frames_{};
    uint32_t current_frame_ = 0;
    uint32_t current_image_index_ = 0;
    bool frame_active_ = false;
    bool main_pass_active_ = false;
    bool imgui_initialized_ = false;
};

}  // namespace astro_ui
