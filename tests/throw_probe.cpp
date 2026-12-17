struct Token {int value;};
__attribute__((noinline)) static void raiseToken(int value){throw Token{value};}
extern "C" int catchGuestException(int value){
    try {raiseToken(value);}
    catch(const Token& token){return token.value;}
    return 0;
}
