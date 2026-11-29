using System.Numerics;
using Waffle.Scripting.Internal;

namespace Waffle;

// Typed component views: zero-allocation structs over the entity id; properties read/write the native component via the ABI.

/// <summary>Box2D rigidbody view. Missing when the entity has no Rigidbody2DComponent.</summary>
public readonly unsafe struct Rigidbody2D
{
    private readonly Entity _entity;
    internal Rigidbody2D(Entity entity) => _entity = entity;

    public Vector2 Velocity
    {
        get
        {
            float vx = 0, vy = 0;
            NativeApi.GetLinearVelocity(_entity.Id, &vx, &vy);
            return new Vector2(vx, vy);
        }
        set => NativeApi.SetLinearVelocity(_entity.Id, value.X, value.Y);
    }

    public float AngularVelocity
    {
        get => NativeApi.GetAngularVelocity(_entity.Id);
        set => NativeApi.SetAngularVelocity(_entity.Id, value);
    }

    public float GravityScale
    {
        get => NativeApi.GetGravityScale(_entity.Id);
        set => NativeApi.SetGravityScale(_entity.Id, value);
    }

    public bool FixedRotation
    {
        get => NativeApi.IsFixedRotation(_entity.Id) != 0;
        set => NativeApi.SetFixedRotation(_entity.Id, value ? 1 : 0);
    }

    public bool IsSensor
    {
        get => NativeApi.IsSensor(_entity.Id) != 0;
        set => NativeApi.SetSensor(_entity.Id, value ? 1 : 0);
    }

    public BodyType BodyType
    {
        get => (BodyType)NativeApi.GetRigidBodyType(_entity.Id);
        set => NativeApi.SetRigidBodyType(_entity.Id, (int)value);
    }

    public void AddForce(Vector2 force) => NativeApi.ApplyForce(_entity.Id, force.X, force.Y);
    public void AddImpulse(Vector2 impulse) => NativeApi.ApplyLinearImpulse(_entity.Id, impulse.X, impulse.Y);
    public void AddTorque(float torque) => NativeApi.ApplyTorque(_entity.Id, torque);
    public void AddAngularImpulse(float impulse) => NativeApi.ApplyAngularImpulse(_entity.Id, impulse);

    public float Friction
    {
        set => NativeApi.SetFriction(_entity.Id, value);
    }

    public float Restitution
    {
        set => NativeApi.SetRestitution(_entity.Id, value);
    }
}

/// <summary>Jolt 3D rigidbody view. Missing when the entity has no Rigidbody3DComponent.</summary>
public readonly unsafe struct Rigidbody3D
{
    private readonly Entity _entity;
    internal Rigidbody3D(Entity entity) => _entity = entity;

    public Vector3 Velocity
    {
        get
        {
            float vx = 0, vy = 0, vz = 0;
            NativeApi.GetLinearVelocity3D(_entity.Id, &vx, &vy, &vz);
            return new Vector3(vx, vy, vz);
        }
        set => NativeApi.SetLinearVelocity3D(_entity.Id, value.X, value.Y, value.Z);
    }

    public Vector3 AngularVelocity
    {
        get
        {
            float wx = 0, wy = 0, wz = 0;
            NativeApi.GetAngularVelocity3D(_entity.Id, &wx, &wy, &wz);
            return new Vector3(wx, wy, wz);
        }
        set => NativeApi.SetAngularVelocity3D(_entity.Id, value.X, value.Y, value.Z);
    }

    public BodyType BodyType
    {
        get => (BodyType)NativeApi.GetBodyType3D(_entity.Id);
        set => NativeApi.SetBodyType3D(_entity.Id, (int)value);
    }

    public void AddForce(Vector3 force) => NativeApi.AddForce3D(_entity.Id, force.X, force.Y, force.Z);
    public void AddImpulse(Vector3 impulse) => NativeApi.AddImpulse3D(_entity.Id, impulse.X, impulse.Y, impulse.Z);
    public void AddTorque(Vector3 torque) => NativeApi.AddTorque3D(_entity.Id, torque.X, torque.Y, torque.Z);
}

/// <summary>3D mesh view: color and alpha (the mesh itself is an editor-assigned asset).</summary>
public readonly unsafe struct MeshRenderer
{
    private readonly Entity _entity;
    internal MeshRenderer(Entity entity) => _entity = entity;

    public Color Color
    {
        get
        {
            float r = 1, g = 1, b = 1, a = 1;
            NativeApi.GetColor(_entity.Id, &r, &g, &b, &a);
            return new Color(r, g, b, a);
        }
        set => NativeApi.SetColor(_entity.Id, value.R, value.G, value.B, value.A);
    }

    public float Alpha
    {
        set => NativeApi.SetAlpha(_entity.Id, value);
    }
}

/// <summary>Transform view (position / rotation / scale, plus translate).</summary>
public readonly unsafe struct Transform2D
{
    private readonly Entity _entity;
    internal Transform2D(Entity entity) => _entity = entity;

    public Vector3 Position
    {
        get => _entity.Position;
        set => _entity.Position = value;
    }

    /// <summary>Z-only rotation in radians (the 2D workhorse).</summary>
    public float Rotation2D
    {
        get
        {
            Vector3 r = Interop.GetRotation(_entity.Id);
            return r.Z;
        }
        set => NativeApi.SetRotation2D(_entity.Id, value);
    }

    public Vector3 Rotation
    {
        get => Interop.GetRotation(_entity.Id);
        set => Interop.SetRotation(_entity.Id, value);
    }

    public Vector3 Scale
    {
        get => Interop.GetScale(_entity.Id);
        set => Interop.SetScale(_entity.Id, value);
    }

    public void Translate(Vector3 delta) => NativeApi.Translate(_entity.Id, delta.X, delta.Y, delta.Z);
}

/// <summary>
/// Full transform view for 2D and 3D entities: position, rotation (Euler, radians), scale,
/// plus the world-space view axes derived from the rotation. Maps to the same component as
/// Transform2D - use either view for the same entity (this one is the 3D-friendly spelling).
/// </summary>
public readonly unsafe struct Transform
{
    private readonly Entity _entity;
    internal Transform(Entity entity) => _entity = entity;

    public Vector3 Position
    {
        get => _entity.Position;
        set => _entity.Position = value;
    }

    /// <summary>Euler rotation in radians (x = pitch, y = yaw, z = roll).</summary>
    public Vector3 Rotation
    {
        get => Interop.GetRotation(_entity.Id);
        set => Interop.SetRotation(_entity.Id, value);
    }

    public Vector3 Scale
    {
        get => Interop.GetScale(_entity.Id);
        set => Interop.SetScale(_entity.Id, value);
    }

    /// <summary>Pitch in radians (rotation around X). Positive looks up.</summary>
    public float Pitch { get => Rotation.X; set => Rotation = new Vector3(value, Rotation.Y, Rotation.Z); }

    /// <summary>Yaw in radians (rotation around Y). Positive turns left.</summary>
    public float Yaw { get => Rotation.Y; set => Rotation = new Vector3(Rotation.X, value, Rotation.Z); }

    /// <summary>Roll in radians (rotation around Z).</summary>
    public float Roll { get => Rotation.Z; set => Rotation = new Vector3(Rotation.X, Rotation.Y, value); }

    /// <summary>The direction the entity looks along (its rotated -Z axis). Setting it writes a
    /// pitch/yaw rotation that points at the given direction; the current roll is kept.</summary>
    public Vector3 Forward
    {
        get
        {
            Vector3 r = Rotation;
            Quaternion q = Quaternion.CreateFromYawPitchRoll(r.Y, r.X, r.Z);
            return Vector3.Normalize(Vector3.Transform(new Vector3(0f, 0f, -1f), q));
        }
        set
        {
            Vector3 f = Vector3.Normalize(value);
            float yaw = MathF.Atan2(-f.X, -f.Z);
            float pitch = MathF.Asin(System.Math.Clamp(f.Y, -1f, 1f));
            Rotation = new Vector3(pitch, yaw, Roll);
        }
    }

    /// <summary>The entity's right axis (its rotated +X axis).</summary>
    public Vector3 Right
    {
        get
        {
            Vector3 r = Rotation;
            Quaternion q = Quaternion.CreateFromYawPitchRoll(r.Y, r.X, r.Z);
            return Vector3.Normalize(Vector3.Transform(Vector3.UnitX, q));
        }
    }

    /// <summary>The entity's up axis (its rotated +Y axis).</summary>
    public Vector3 Up
    {
        get
        {
            Vector3 r = Rotation;
            Quaternion q = Quaternion.CreateFromYawPitchRoll(r.Y, r.X, r.Z);
            return Vector3.Normalize(Vector3.Transform(Vector3.UnitY, q));
        }
    }

    public void Translate(Vector3 worldDelta) => Position += worldDelta;
}

/// <summary>Sprite view: color, alpha and runtime texture swapping.</summary>
public readonly unsafe struct SpriteRenderer
{
    private readonly Entity _entity;
    internal SpriteRenderer(Entity entity) => _entity = entity;

    public Color Color
    {
        get
        {
            float r = 1, g = 1, b = 1, a = 1;
            NativeApi.GetColor(_entity.Id, &r, &g, &b, &a);
            return new Color(r, g, b, a);
        }
        set => NativeApi.SetColor(_entity.Id, value.R, value.G, value.B, value.A);
    }

    public float Alpha
    {
        set => NativeApi.SetAlpha(_entity.Id, value);
    }

    /// <summary>Swaps the sprite texture from an asset-relative path.</summary>
    public void SetTexture(string path)
    {
        byte[] utf8 = NativeApi.Utf8(path);
        fixed (byte* p = utf8)
        {
            NativeApi.SetTexture(_entity.Id, p);
            NativeApi.Release(utf8);
        }
    }
}

/// <summary>Sprite animator view.</summary>
public readonly unsafe struct Animator2D
{
    private readonly Entity _entity;
    internal Animator2D(Entity entity) => _entity = entity;

    public bool IsPlaying => NativeApi.IsAnimationPlaying(_entity.Id) != 0;

    public void Play(string clipName)
    {
        byte[] utf8 = NativeApi.Utf8(clipName);
        fixed (byte* p = utf8)
        {
            NativeApi.PlayAnimation(_entity.Id, p);
            NativeApi.Release(utf8);
        }
    }

    public void Stop() => NativeApi.StopAnimation(_entity.Id);
    public void Pause() => NativeApi.PauseAnimation(_entity.Id);
    public void SetFrame(int index) => NativeApi.SetAnimationFrame(_entity.Id, index);
}

/// <summary>Game UI text view (UITextComponent).</summary>
public readonly unsafe struct UIText
{
    private readonly Entity _entity;
    internal UIText(Entity entity) => _entity = entity;

    public string Text
    {
        get
        {
            byte[] buffer = new byte[256];
            fixed (byte* p = buffer)
            {
                int written = NativeApi.GetUIText(_entity.Id, p, buffer.Length);
                return written >= 0 ? NativeApi.ReadUtf8(p, buffer.Length) : string.Empty;
            }
        }
        set
        {
            byte[] utf8 = NativeApi.Utf8(value);
            fixed (byte* p = utf8)
            {
                NativeApi.SetUIText(_entity.Id, p);
                NativeApi.Release(utf8);
            }
        }
    }
}

/// <summary>Game UI progress bar view (UIProgressBarComponent).</summary>
public readonly unsafe struct UIProgress
{
    private readonly Entity _entity;
    internal UIProgress(Entity entity) => _entity = entity;

    /// <summary>Bar fill, clamped to 0..1.</summary>
    public float Value
    {
        set => NativeApi.SetUIProgress(_entity.Id, value);
    }
}

/// <summary>Particle emitter view. Missing when the entity has no ParticleSystemComponent.</summary>
public readonly unsafe struct ParticleSystem
{
    private readonly Entity _entity;
    internal ParticleSystem(Entity entity) => _entity = entity;

    /// <summary>Live particle count this frame.</summary>
    public int AliveCount => NativeApi.ParticleAliveCount(_entity.Id);

    /// <summary>Spawning on/off (the configured spawn rate is preserved while off).</summary>
    public bool Emitting
    {
        get => NativeApi.ParticleIsEmitting(_entity.Id) != 0;
        set => NativeApi.ParticleSetEmitting(_entity.Id, value ? 1 : 0);
    }

    /// <summary>One-shot emission burst (impacts, explosions) - capped by the component's MaxParticles.</summary>
    public void Burst(int count) => NativeApi.ParticleBurst(_entity.Id, count);
}
