namespace Gearbox;

public static class Drive
{
#if FAST
    public static int Apply(int step) => step * 3;
#else
    public static int Apply(int step) => step;
#endif
}
